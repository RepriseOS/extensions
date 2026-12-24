/* SPDX-License-Identifier: GPL-3.0-only */

#include "schedule.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "sun.h"
#include <stddef.h>

int schedule_minute(int value)
{
    value %= 1440;
    return value < 0 ? value + 1440 : value;
}

static int day_of_year(int day, int month, int year)
{
    static const uint16_t before[12] = {0,   31,  59,  90,  120, 151,
                                        181, 212, 243, 273, 304, 334};
    int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (month < 1 || month > 12)
        return 1;
    return before[month - 1] + day + (leap && month > 2);
}

void schedule_read(struct schedule *out)
{
    uint8_t *browser = App ? *(uint8_t **)((uint8_t *)App + App_browser) : NULL;
    uint8_t *preferences =
        browser ? *(uint8_t **)(browser + MediaBrowser_preferences) : NULL;
    int place =
        preferences
            ? sun_place(*(uint32_t *)(preferences + PreferencesFile_time_zone_id))
            : -1;
    out->state = SCHEDULE_NO_ZONE;
    out->now = out->set = out->rise = 0;
    if (place < 0)
        return;
    uint8_t now[DateTime_bytes] __attribute__((aligned(4)));
    int16_t zone = 0;
    uint8_t dst = 0;
    RTC_ReadDateTime((struct DateTime *)now);
    RTC_GetZoneOffsets(&zone, &dst);
    int year = now[DateTime_year] | now[DateTime_year + 1] << 8;
    switch (sun_times(place, day_of_year(now[DateTime_day], now[DateTime_month], year),
                      &out->rise, &out->set)) {
    case SUN_NEVER_RISES:
        out->state = SCHEDULE_NEVER_RISES;
        return;
    case SUN_NEVER_SETS:
        out->state = SCHEDULE_NEVER_SETS;
        return;
    default:
        break;
    }
    /* The clock keeps local time: the zone and daylight saving are applied. */
    out->state = SCHEDULE_RISES;
    out->now = now[DateTime_hour] * 60 + now[DateTime_minute];
    out->set += zone + dst;
    out->rise += zone + dst;
}

int schedule_night(const struct schedule *s)
{
    switch (s->state) {
    case SCHEDULE_RISES:
        return schedule_minute(s->now - s->set) < schedule_minute(s->rise - s->set);
    case SCHEDULE_NEVER_RISES:
        return 1;
    default:
        return 0;
    }
}

/* The extension's translations/en.toml names set_a_time_zone and sunset_to_sunrise. */
extern rv_extension_handle self;

const char *schedule_caption(void)
{
    struct schedule s;
    schedule_read(&s);
    return rv_text(self, s.state == SCHEDULE_NO_ZONE ? RV_TEXT(set_a_time_zone)
                                                     : RV_TEXT(sunset_to_sunrise));
}

static struct rv_timer *minute_timer, *retry_timer;
static void (*apply_schedule)(const struct schedule *);
static int zone_known;

static void schedule_tick(void *arg)
{
    if (arg)
        retry_timer = NULL;
    struct schedule s;
    schedule_read(&s);
    apply_schedule(&s);
    if (zone_known != (s.state != SCHEDULE_NO_ZONE)) {
        zone_known = !zone_known;
        rv_ui_refresh(self, NULL);
    }
}

static void check_soon(void)
{
    if (!retry_timer)
        retry_timer = rv_timer_start(self, 1000, 0, schedule_tick, &retry_timer);
}

void schedule_watch(void (*follow)(const struct schedule *))
{
    apply_schedule = follow;
    if (!follow) {
        rv_timer_cancel(self, &minute_timer);
        rv_timer_cancel(self, &retry_timer);
    } else if (!minute_timer) {
        minute_timer = rv_timer_start(self, 60000, 1, schedule_tick, NULL);
        /* Preferences may still be loading at boot. Retry once the browser
         * has the preferences object that names the time zone. */
        struct schedule s;
        schedule_read(&s);
        zone_known = s.state != SCHEDULE_NO_ZONE;
        if (!zone_known)
            check_soon();
    }
}

uint32_t schedule_sleep(uint32_t mode, const void *next)
{
    uint32_t flags = rv_hook_next(next, mode, 0, 0, 0, 0, 0);
    /* The core resumes the minute timer. Check the clock on the event loop
     * after the display resumes instead of waiting a full minute. */
    if (apply_schedule)
        check_soon();
    return flags;
}

void schedule_unload(void)
{
    minute_timer = retry_timer = NULL;
    apply_schedule = NULL;
}
