/* SPDX-License-Identifier: GPL-3.0-only */

/* Date & Time > 24 Hour Clock: the clock that Now Playing shows with the
 * backlight off draws Property_IdleClockTime of the Now Playing model. The
 * model formats it as DateFormatKind_ShortTimeNoAmPm. The setting changes only
 * the pattern of DateFormatKind_ShortTime, so that clock stays at 12 hours.
 * With the setting on, the time is formatted here as DateFormatKind_ShortTime,
 * which then has no AM or PM either.
 *
 * ARM code: DateTime_GetCurrent ends in Apple's memcpy, which returns to its
 * caller without a change to Thumb. */

#include "../fix.h"
#include "osos-2.0.5.h"

static char text[16];

static uint32_t on_property(void *model, uint32_t type, uint32_t property,
                            const char **out, const void *next)
{
    if (type == Property_String && property == Property_IdleClockTime) {
        void *strings = UI_GetResourceService();
        _Alignas(4) uint8_t now[DateTime_bytes];
        if (RV_FIELD(strings, LanguageResourceService_time_format_24, uint8_t)) {
            DateTime_GetCurrent((struct DateTime *)now);
            if (LanguageResourceService_FormatDate(strings, text, sizeof text,
                                                   DateFormatKind_ShortTime,
                                                   (struct DateTime *)now)) {
                *out = text;
                return 1;
            }
        }
    }
    return rv_hook_next(next, (uint32_t)model, type, property, (uint32_t)out, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_NowPlayingModel_Property_slot, on_property),
};

const struct fix idle_clock_time = FIX(hooks);
