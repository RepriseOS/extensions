/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's Universal Dock makes a loud noise at its audio output when the iPod cuts off
 * the 3.3 V that it gives the dock, as every reset does. It stays quiet when they go down
 * within one second and are cut off some time later. Three seconds were as loud as no
 * fall at all, and half a second, cut off at once, was louder. */

#include "quiet.h"
#include "chip.h"
#include "osos-2.0.5.h"

enum {
    TICK_MS = 100,
    REST_TICKS = 2000 / TICK_MS, /* at the lowest voltage */
    USUAL = 3300,                /* mV */
    LOWEST = 900,
};

/* The modes of Accessory_SetPowerMode. */
enum { AccessoryPower_Off = 1, AccessoryPower_On = 2 };

static struct rv_timer *timer;
static uint32_t ticks, fall_ticks;
static uint8_t started, done;

static void on_tick(void *arg)
{
    (void)arg;
    ticks++;
    if (ticks <= fall_ticks) {
        PMU_SetHcldo(USUAL - (USUAL - LOWEST) * ticks / fall_ticks);
    } else if (ticks == fall_ticks + REST_TICKS) {
        Accessory_SetPowerMode(AccessoryPower_Off);
        rv_timer_cancel(self, &timer);
        done = 1;
    }
}

void quiet_start(uint32_t fall)
{
    started = 1;
    AudioCodec_SetPowerMode(ChipPower_Down);
    ticks = 0;
    fall_ticks = fall / TICK_MS;
    timer = fall_ticks ? rv_timer_start(self, TICK_MS, 1, on_tick, NULL) : NULL;
    done = !timer; /* then the dock is not quiet */
}

int quiet_is_done(void)
{
    return done;
}

void quiet_end(void)
{
    if (!started)
        return;
    rv_timer_cancel(self, &timer);
    if (ticks)
        Accessory_SetPowerMode(AccessoryPower_On);
    AudioCodec_SetPowerMode(ChipPower_Up);
    started = done = 0;
}
