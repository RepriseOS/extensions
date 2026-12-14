/* SPDX-License-Identifier: GPL-3.0-only */

/* Sleep Timer in the Now Playing context menu: Apple's sleep timer choices as
 * a full-width list. Choosing one sets the stock timer, the one Extras >
 * Alarms > Sleep Timer sets, and returns to Now Playing. While the timer runs,
 * Now Playing shows the minutes left and a moon before the shuffle icon. */

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_ui.h"

#define POLL_MS 2000 /* the App counts the minutes on its own timer */

static rv_extension_handle self;
static struct rv_timer *poll;
static uint32_t shown; /* minutes Now Playing shows, 0 for none */
static char label[16];
static char left[8];

static void *service(void)
{
    return AlarmsService_Get();
}

static uint32_t active_choice(void)
{
    return RV_FIELD(service(), AlarmsService_sleep_timer_choice, uint32_t);
}

static uint32_t remaining(void)
{
    return RV_FIELD(App, App_sleep_timer_remaining, uint32_t);
}

static void tick(void *arg)
{
    (void)arg;
    uint32_t want = active_choice() ? remaining() : 0;
    if (want != shown)
        rv_ui_refresh(self, NULL);
    if (!active_choice())
        rv_timer_cancel(self, &poll);
}

static int running(const struct rv_context *ctx)
{
    (void)ctx;
    if (!active_choice()) {
        shown = 0;
        return 0;
    }
    if (!poll)
        poll = rv_timer_start(self, POLL_MS, 1, tick, NULL);
    return 1;
}

/* From an hour, h:mm. */
static const char *minutes_left(const struct rv_context *ctx)
{
    (void)ctx;
    shown = remaining();
    if (shown < 60)
        rv_format(left, sizeof left, "%lu", shown);
    else
        rv_format(left, sizeof left, "%lu:%02lu", shown / 60, shown % 60);
    return left;
}

static uint32_t count(const struct rv_context *ctx)
{
    (void)ctx;
    return RV_FIELD(service(), AlarmsService_sleep_timer_choice_count, uint32_t);
}

static const char *row(const struct rv_context *ctx, uint32_t index,
                       const char **detail)
{
    (void)ctx;
    *detail = NULL;
    const uint8_t *choices =
        RV_FIELD(service(), AlarmsService_sleep_timer_choices, const uint8_t *);
    uint32_t minutes = RV_FIELD(choices + index * SleepTimerChoice_bytes,
                                SleepTimerChoice_minutes, uint32_t);
    if (!minutes)
        return rv_text(self, RV_TEXT_STOCK(off));
    rv_format(label, sizeof label, rv_text(self, RV_TEXT(minutes)), minutes);
    return label;
}

static int choose(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    AlarmsService_SelectSleepTimer(service(), index);
    rv_ui_refresh(self, NULL);
    return 1;
}

static uint32_t active(const struct rv_context *ctx)
{
    (void)ctx;
    return active_choice();
}

static const struct rv_screen screens[] = {
    RV_SCREEN_DYNAMIC_LIST("timer", RV_TEXT(sleep_timer), count, row,
                           .dynamic.select = choose, .layout = RV_LAYOUT_FULL,
                           .dynamic.initial = active),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_NOW_PLAYING_CONTEXT, 0,
                  RV_ROW_PUSH(RV_TEXT(sleep_timer), "timer")),
};

static const struct rv_indicator indicators[] = {
    {.text = minutes_left, .icon = RV_BITMAP("moon"), .available = running},
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
    RV_INDICATORS(indicators),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
