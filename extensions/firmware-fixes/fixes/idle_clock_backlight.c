/* SPDX-License-Identifier: GPL-3.0-only */

/* Waking from the Now Playing idle clock (shown while playing on battery), the
 * firmware switches the backlight on while the clock is still on screen, so
 * its white page flashes before Now Playing slides back in. The clock's
 * controller is already gone by then (the slide animates a snapshot). While a
 * clock exists, or right after the last one is gone, the brightness and
 * backlight-on requests wait, and a timer of the sleep service applies them
 * after WAKE_DELAY_MS. A backlight-off request drops them. */

#include "osos-2.0.5.h"
#include "../fix.h"

enum { WAKE_DELAY_MS = 350 };

static unsigned int idle_clocks;
static unsigned int waking;
static void *pending_backlight;
static int pending_level = -1;
static _Alignas(4) uint8_t wake_timer[EventTimer_bytes];
static unsigned int wake_timer_ready;

static int set_level(void *backlight, int level)
{
    return ((int (*)(void *, int))ADDR_BacklightDriver_SetLevel)(backlight, level);
}

static int enable(void *backlight, int on)
{
    return ((int (*)(void *, int))ADDR_BacklightDriver_Enable)(backlight, on);
}

/* The timer posts to the sleep service's own queue; its event comes back
 * through on_timer. */
static void arm_wake_timer(void)
{
    if (!wake_timer_ready) {
        uint8_t *service = ((uint8_t * (*)(void)) ADDR_SleepService_Get)();
        void *queue = RV_FIELD(service, SleepService_second_timer + EventTimer_event_queue, void *);
        EventTimer_Init(wake_timer, 0, service, queue);
        wake_timer_ready = 1;
    }
    Timer_Stop(wake_timer);
    Timer_SetPeriod(wake_timer, WAKE_DELAY_MS);
    Timer_Start(wake_timer);
}

static int holding(void)
{
    return idle_clocks || waking;
}

static void hold(void *backlight)
{
    if (!pending_backlight)
        arm_wake_timer();
    pending_backlight = backlight;
}

static void drop(void)
{
    waking = 0;
    pending_backlight = 0;
    pending_level = -1;
}

static void release(void)
{
    void *backlight = pending_backlight;
    int level = pending_level;
    drop();
    if (!backlight)
        return;
    if (level >= 0)
        set_level(backlight, level);
    enable(backlight, 1);
}

/* Setting a nonzero level also switches the backlight on. */
static int on_set_level(void *backlight, int level, const void *next)
{
    if (level && holding()) {
        hold(backlight);
        pending_level = level;
        return 0;
    }
    return rv_hook_next(next, (uint32_t)backlight, level, 0, 0, 0, 0);
}

static int on_enable(void *backlight, int on, const void *next)
{
    if (on && holding()) {
        hold(backlight);
        return 0;
    }
    if (!on)
        drop();
    return rv_hook_next(next, (uint32_t)backlight, on, 0, 0, 0, 0);
}

static int on_timer(void *service, const uint8_t *event, const void *next)
{
    if (RV_FIELD(event, TimerEventPayload_timer, void *) == wake_timer) {
        release();
        return 1;
    }
    return rv_hook_next(next, (uint32_t)service, (uint32_t)event, 0, 0, 0, 0);
}

static void *on_create(void *a, void *b, void *c, void *d, const void *next)
{
    void *clock = (void *)rv_hook_next(next, (uint32_t)a, (uint32_t)b, (uint32_t)c,
                                       (uint32_t)d, 0, 0);
    if (clock)
        idle_clocks++;
    return clock;
}

static void idle_clock_gone(void)
{
    if (idle_clocks && !--idle_clocks)
        waking = 1;
}

static void *on_destroy(void *clock, const void *next)
{
    clock = (void *)rv_hook_next(next, (uint32_t)clock, 0, 0, 0, 0, 0);
    idle_clock_gone();
    return clock;
}

/* The deleting destructor calls the plain one directly, not through its slot. */
static void on_delete(void *clock, const void *next)
{
    rv_hook_next(next, (uint32_t)clock, 0, 0, 0, 0, 0);
    idle_clock_gone();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_SleepService_HandleTimer_call, on_timer),
    RV_HOOK_FILTER(RV_SITE_IdleClock_Create_literal, on_create),
    RV_HOOK_FILTER(RV_SITE_IdleClock_Destroy_slot, on_destroy),
    RV_HOOK_FILTER(RV_SITE_IdleClock_Delete_slot, on_delete),
    RV_HOOK_FILTER(RV_SITE_BacklightDriver_SetLevel_slot, on_set_level),
    RV_HOOK_FILTER(RV_SITE_BacklightDriver_Enable_slot, on_enable),
};

const struct fix idle_clock_backlight = FIX(hooks);
