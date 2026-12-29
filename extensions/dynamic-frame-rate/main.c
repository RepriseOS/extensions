/* SPDX-License-Identifier: GPL-3.0-only */

/* The UI loop's rate follows what happens on screen.
 *
 * Each pass of the loop waits for a timer, draws and then handles messages.
 * on_wait picks the length of the wait from the last pass. A message for the
 * UI ends the wait early.
 *
 * The tasks that pass wheel motion and timers on to the UI have its priority.
 * They run only while it blocks, so even an overdue pass waits for YIELD_MS.
 *
 * Animations compute their state from the clock and keep their speed at any
 * rate. The panel keeps its picture. A pass with nothing to draw sends none.
 *
 * Apple requests the highest CPU speed while the backlight is on. lower_cpu
 * drops that request a second after the last input. Apple's governor picks the
 * speed then, as it does with the backlight off. set_floor keeps it from the
 * lowest ones for a drifting cover and the loading picture. raise_cpu makes the
 * request again on input, for an animation, for pictures of another task and
 * for pictures that follow each other. At a low speed the panel shows a part
 * of the last one.
 *
 * A canvas with Smooth Motion on gets passes every FAST_MS and the highest CPU
 * speed without input. */

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_sites.h"
#include "rv_system.h"
#include "rv_ui.h"

enum {
    /* The shortest wait. */
    YIELD_MS = 1,
    FAST_MS = 16,
    DRIFT_MS = 25,
    STEADY_MS = 33,
    IDLE_MS = 1000,
    /* How long input counts as recent. */
    INPUT_US = 1000000,
    /* How long the wait goes by the slowest picture of a turn. */
    EVEN_US = 500000,
    /* Costs this close to the slowest count as the same. */
    EVEN_COST_US = 2000,
    /* How long passes go on after a picture. */
    SETTLE_US = 200000,
    /* The CPU slows down this long after the last input. */
    QUIET_US = 1000000,
    /* How long the pictures of another task count as recent. */
    FOREIGN_US = 2000000,
    /* The rhythm of Apple's loop, for views that count passes. */
    TICK_US = 33000,
    /* A message costs two passes. From this many in a second, passes come
     * every STEADY_MS and take the messages along. */
    CROWD = 15,
    CROWD_US = 1000000,
    /* A drifting cover moves on every second tick. */
    SHOWCASE_MS = 66,
};

#define Backlight_On 4
/* The layer of a developer strip: Apple's own or Developer Tools'. */
#define STRIP_LAYER 4
#define Showcase_Fade_Step 0x5a
/* Half the full speed. At the next level a cover can take longer than SHOWCASE_MS. */
#define CpuSpeed_Moving 1

static void *loop_timer;
static void *ui_queue;
static uint32_t ui_task;

/* What may end the current wait early. */
enum { NOTHING, ONLY_INPUT, ANY_MESSAGE };

static volatile uint8_t waiting;
/* A message was sent since the last wait began. */
static volatile uint8_t unseen;
/* Tasks that block until the UI handles their message. */
static volatile uint32_t blocked_senders;
/* Messages sent to the UI. Senders on several tasks may lose a count. */
static volatile uint32_t posted;
/* `posted` at the start of the current second. `crowded` rates the last one. */
static uint32_t crowd_from, crowd_at;
static uint8_t crowded;
/* Start of the current pass and of the last one that made a picture. */
static uint32_t pass_at, picture_at;
static uint8_t made_picture, recent_picture;
/* Pictures follow each other without a counting view. */
static uint8_t steady_pictures;
/* The last pass a message of a Smooth Motion canvas brought forward. */
static uint32_t early_at;

enum { KEY = 1, WHEEL };

static volatile uint8_t input;
static uint32_t input_at;
static uint8_t recent_input;
/* The last input was the wheel. */
static uint8_t turning;
/* The slowest recent pass while the wheel moves an animation. */
static uint32_t even_us, even_at;
/* The last pass was part of a turn. */
static uint8_t even;
/* The last picture another task asked for. */
static volatile uint32_t foreign_at;
static volatile uint8_t foreign;
static uint8_t lowered;
/* The slowest level in use, CpuSpeedLevel_Slowest for all of them. */
static uint32_t clock_floor = CpuSpeedLevel_Slowest;
/* Ticks the counting views get in this pass, and the time they are paid up to. */
static uint32_t ticks, ticks_at;
/* The ticks the chosen wait spans. A slow pass adds none: a view that catches
 * up jumps. */
static uint32_t planned_ticks = 1;
/* A counting view exists. */
static uint8_t counting;
/* The longest wait a counting view allows, 0 for no limit. */
static uint32_t counting_ms;

/* The first list holds the running AnimationTimers, which leave it when they
 * finish. The other lists hold values that follow them and stay linked. */
static int animating(void)
{
    void *const *lists = AnimationManager_Instance;
    /* Apple's loop skips the animations while the panel is off. */
    return lists && lists[0] && !*(const volatile uint32_t *)&Lcd_powered_off;
}

static int backlight_on(void)
{
    return *(const volatile uint8_t *)&Backlight_state == Backlight_On;
}

/* A view that moves at rest needs a steady speed for even pictures. The levels below
 * `floor` get its dividers. SetLevel compares the rows of the old and the new level, so
 * they change while a faster level is on. Level 0 has a higher core voltage than the
 * others, so its row is never copied. */
static void set_floor(uint32_t floor)
{
    static uint32_t rows[CpuSpeedLevel_Slowest + 1][4];
    volatile uint32_t *level = (volatile uint32_t *)&CpuSpeed_level;
    if (floor == clock_floor)
        return;
    if (!rows[0][0])
        for (int i = 0; i < 16; i++)
            rows[i / 4][i % 4] = CpuSpeed_dividers[i / 4][i % 4];
    uint32_t safe = floor < clock_floor ? floor : clock_floor;
    uint32_t irq = rv_irq_save();
    while (*level > safe)
        CpuSpeed_StepFaster();
    for (uint32_t row = 1; row <= CpuSpeedLevel_Slowest; row++)
        for (int i = 0; i < 4; i++)
            CpuSpeed_dividers[row][i] = rows[row < floor ? row : floor][i];
    clock_floor = floor;
    rv_irq_restore(irq);
}

static uint32_t wanted_floor(void)
{
    if (!counting_ms || !lowered || !backlight_on())
        return CpuSpeedLevel_Slowest;
    return CpuSpeed_Moving;
}

static void lower_cpu(void)
{
    if (!(CpuSpeed_state[CpuSpeedState_requests / 4] & CpuSpeedRequest_Backlight) ||
        !backlight_on() || GamesService_IsGameActive(GamesService_Get()))
        return;
    lowered = 1;
    CpuSpeed_SetRequest_thunk(0, CpuSpeedRequest_Backlight);
}

static void raise_cpu(void)
{
    set_floor(CpuSpeedLevel_Slowest);
    if (!lowered)
        return;
    lowered = 0;
    if (!backlight_on())
        return;
    CpuSpeed_SetRequest_thunk(1, CpuSpeedRequest_Backlight);
    CpuSpeed_Apply_thunk();
}

/* The cost of a picture varies. A wait that follows each one gives pictures at uneven
 * times, which shows on covers that move at an even speed. */
static uint32_t even_cost(uint32_t cost_us, uint32_t now, int moving)
{
    int held = even && now - even_at < EVEN_US;
    even = turning && recent_input && moving;
    held = held && even;
    if (!held || cost_us + EVEN_COST_US >= even_us) {
        even_us = held && cost_us < even_us ? even_us : cost_us;
        even_at = now;
    }
    return even_us;
}

/* Milliseconds between two pictures. A pass longer than the wanted interval
 * leaves a gap for other tasks, up to STEADY_MS in all. */
static uint32_t interval(uint32_t cost_us, int moving, int smooth)
{
    uint32_t want = recent_input || smooth ? FAST_MS : moving ? DRIFT_MS : STEADY_MS;
    uint32_t least = cost_us / 1000 + 4;
    if (least > want)
        want = least < STEADY_MS ? least : STEADY_MS;
    return want;
}

/* Work that no further message announces. The power controller handles one of
 * its events in each pass. */
static int steady_work(void)
{
    return blocked_senders ||
           RV_FIELD(PowerController_Get(), PowerController_event_count, uint32_t);
}

static uint32_t choose_wait(uint32_t now)
{
    uint32_t messages = posted;
    int message = unseen;
    int moving = animating();
    int smooth = rv_ui_smooth_motion_active();
    unseen = 0;
    if (made_picture) {
        steady_pictures =
            recent_picture && pass_at - picture_at <= SETTLE_US && !counting_ms;
        recent_picture = 1;
        picture_at = pass_at;
    } else if (recent_picture && now - picture_at > SETTLE_US) {
        recent_picture = steady_pictures = 0;
    }
    /* Another task may have drawn after `now` was read, so an age just below
     * zero is new. Any other age is old, also after a long sleep. */
    if (foreign && now - foreign_at + STEADY_MS * 1000 > FOREIGN_US + STEADY_MS * 1000)
        foreign = 0;
    if (steady_pictures || smooth)
        raise_cpu();
    else if (!recent_input && !moving && !foreign && now - input_at > QUIET_US)
        lower_cpu();
    set_floor(wanted_floor());
    if (now - crowd_at >= CROWD_US) {
        crowded = messages - crowd_from >= CROWD && now - crowd_at < 2 * CROWD_US;
        crowd_from = messages;
        crowd_at = now;
    }
    uint32_t gap = interval(even_cost(now - pass_at, now, moving), moving, smooth);
    if (message && (recent_input || smooth || !crowded)) {
        /* The handled message may have changed the screen. */
        uint32_t passed = (now - picture_at) / 1000;
        if (recent_picture && passed < gap)
            return gap - passed;
        /* A canvas may tick every millisecond and draw nothing. */
        if (crowded && !recent_input) {
            passed = (now - early_at) / 1000;
            if (passed < FAST_MS)
                return FAST_MS - passed;
            early_at = now;
        }
        return 0;
    }
    if (!smooth && !moving && (!recent_picture || (counting_ms && !recent_input)))
        gap = crowded || steady_work() ? STEADY_MS
              : counting_ms            ? counting_ms
                                       : IDLE_MS;
    if (gap == SHOWCASE_MS)
        planned_ticks = SHOWCASE_MS / STEADY_MS;
    uint32_t passed = (now - pass_at) / 1000;
    return passed < gap ? gap - passed : 0;
}

static void on_wait(void *queue, void *out, void **node, const void *next)
{
    if (loop_timer) {
        uint32_t wait = choose_wait(rv_clock_us());
        if (!wait)
            wait = YIELD_MS;
        Timer_SetPeriod(loop_timer, wait);
        Timer_Start(loop_timer);
        /* An expiry end_wait has posted can outlast this start and costs one
         * early pass. The check below catches a message sent before `waiting`
         * is set. */
        waiting = wait <= FAST_MS     ? NOTHING
                  : wait <= STEADY_MS ? ONLY_INPUT
                                      : ANY_MESSAGE;
        if (waiting && unseen) {
            waiting = NOTHING;
            Timer_Stop(loop_timer);
            Timer_PostExpiry(loop_timer);
        }
    }
    rv_hook_next(next, (uint32_t)queue, (uint32_t)out, (uint32_t)node, 0, 0, 0);
    waiting = NOTHING;
}

static void start_pass(void)
{
    if (input) {
        turning = input == WHEEL;
        input = 0;
        recent_input = 1;
        input_at = pass_at;
    } else if (recent_input && pass_at - input_at > INPUT_US) {
        recent_input = 0;
    }
    /* Ahead of the drawing and of the messages of this pass. */
    if (recent_input || foreign || animating())
        raise_cpu();
    ticks = (pass_at - ticks_at) / TICK_US;
    ticks_at += ticks * TICK_US;
    if (!counting || ticks > planned_ticks) {
        ticks = planned_ticks;
        ticks_at = pass_at;
    }
    planned_ticks = 1;
    counting = 0;
    counting_ms = 0;
}

/* Apple starts the timer here, ahead of the pass. on_wait starts it. */
static void on_start_timer(void *timer, const void *next)
{
    (void)next;
    if (!loop_timer) {
        ui_queue = RV_FIELD(Process_GetCurrent(), ProcessRecord_queue, void *);
        ui_task = Kernel_GetCurrentTask_thunk();
        loop_timer = timer;
        /* The start counts as input: the menus are still loading. */
        input = KEY;
    }
    made_picture = 0;
    pass_at = rv_clock_us();
    start_pass();
}

/* A wait up to FAST_MS runs out by itself. */
static void end_wait(int is_input)
{
    if (waiting < (is_input ? ONLY_INPUT : ANY_MESSAGE))
        return;
    waiting = NOTHING;
    Timer_PostExpiry(loop_timer);
}

static void count_blocked(int change)
{
    uint32_t state = rv_irq_save();
    blocked_senders += (uint32_t)change;
    rv_irq_restore(state);
}

/* PowerController_Get would create the controller. */
static int game_running(void)
{
    const uint8_t *controller = PowerController_Instance;
    return controller && controller[PowerController_game_running];
}

static uint32_t on_message(void *manager, void *queue, const uint32_t *message,
                           int synchronous, const void *next, uint32_t last)
{
    int for_ui = ui_queue && queue == ui_queue, is_input = 0;
    /* The UI's pass for a wheel message takes the motion a game has yet to
     * read. Keys wake the UI in games too. */
    if (for_ui && !synchronous && message[0] == EventMessage_Wheel && game_running())
        for_ui = 0;
    if (for_ui) {
        if (message[0] == EventMessage_Wheel || message[0] == EventMessage_KeyDown ||
            message[0] == EventMessage_KeyUp)
            is_input = 1;
        if (is_input)
            input = message[0] == EventMessage_Wheel ? WHEEL : KEY;
        posted++;
        /* The send returns after the UI has handled the message. The pass that
         * ends the wait can come before the message is in the queue. */
        if (synchronous) {
            count_blocked(1);
            unseen = 1;
            end_wait(is_input);
        }
    }
    uint32_t sent = rv_hook_next(next, (uint32_t)manager, (uint32_t)queue,
                                 (uint32_t)message, (uint32_t)synchronous, last, 0);
    if (for_ui && synchronous) {
        count_blocked(-1);
    } else if (for_ui) {
        unseen = 1;
        end_wait(is_input);
    }
    return sent;
}

/* An event for the power controller. steady_work sees those of the UI's task. */
static void on_power_event(void *controller, uint32_t event, const void *next)
{
    rv_hook_next(next, (uint32_t)controller, event, 0, 0, 0, 0);
    if (Kernel_GetCurrentTask_thunk() == ui_task)
        return;
    unseen = 1;
    end_wait(0);
}

/* A layer hands over a new picture, on the UI's task or another one's. The
 * figures of a developer strip leave the rate and the CPU speed alone. */
static void *on_commit(void *layer, const void *next)
{
    if (layer == GraniteLayerManager_GetLayer(GraniteLayerManager_Get(0), STRIP_LAYER))
        return (void *)rv_hook_next(next, (uint32_t)layer, 0, 0, 0, 0, 0);
    if (Kernel_GetCurrentTask_thunk() == ui_task) {
        made_picture = 1;
    } else {
        foreign_at = rv_clock_us();
        foreign = 1;
        /* The next pass raises the CPU speed. */
        if (lowered) {
            unseen = 1;
            end_wait(0);
        }
    }
    return (void *)rv_hook_next(next, (uint32_t)layer, 0, 0, 0, 0, 0);
}

static void count_ticks(void *client, const void *next)
{
    counting = 1;
    for (uint32_t i = 0; i < ticks; i++)
        rv_hook_next(next, (uint32_t)client, 0, 0, 0, 0, 0);
}

/* The cover that drifts behind a menu. Its fade changes on every tick. */
static void on_showcase(void *client, const void *next)
{
    const uint8_t *view = (const uint8_t *)client - BitmapShowcaseView_frame_client;
    count_ticks(client, next);
    if (RV_FIELD(PowerController_Get(), PowerController_showcase_enabled, uint8_t) &&
        !RV_FIELD(view, BitmapShowcaseView_stopped, uint8_t) &&
        (RV_FIELD(view, BitmapShowcaseView_windows, void *) ||
         RV_FIELD(view, BitmapShowcaseView_next_window, void *)) &&
        !counting_ms)
        counting_ms =
            RV_FIELD(view, BitmapShowcaseView_step, uint32_t) < Showcase_Fade_Step
                ? SHOWCASE_MS
                : STEADY_MS;
}

/* The loading picture: one turn is 60 passes. */
static void on_daisy(void *client, const void *next)
{
    count_ticks(client, next);
    counting_ms = STEADY_MS;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_RunMessageLoop_WaitTick_call, on_wait),
    RV_HOOK_FILTER(RV_SITE_UI_RunMessageLoop_StartTimer_call, on_start_timer),
    RV_HOOK_FILTER(RV_SITE_EventManager_ForwardMessage_entry, on_message),
    RV_HOOK_FILTER(RV_SITE_PowerController_PostEvent_entry, on_power_event),
    RV_HOOK_FILTER(RV_SITE_GraniteLayerManager_Update_Commit_call, on_commit),
    RV_HOOK_FILTER(RV_SITE_BitmapShowcaseView_BeforeFrame_slot, on_showcase),
    RV_HOOK_FILTER(RV_SITE_DaisyView_BeforeFrame_slot, on_daisy),
};

RV_DESCRIPTOR(extension, RV_HOOKS(hooks));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    (void)handle;
    return &extension;
}
