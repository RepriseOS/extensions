/* SPDX-License-Identifier: GPL-3.0-only */

/* Music Recap: its row on the main menu in December. The screen it opens is in
 * screen.c. */

#include "rv_api.h"
#include "rv_ui.h"
#include "today.h"

static rv_extension_handle self;
static struct rv_timer *calendar;

enum { DECEMBER = 1 };
static const struct rv_setting settings[] = {RV_SETTING_BOOL(DECEMBER, 0, 0)};

static int is_december(void)
{
    return recap_today().month == 12;
}

static void refresh_date(void *arg)
{
    (void)arg;
    int december = is_december();
    if (rv_setting_get_int(self, DECEMBER) != december)
        rv_setting_set_int(self, DECEMBER, december);
}

static void changed(uint16_t key)
{
    refresh_date(NULL);
    if (key == RV_SETTING_KEY_ALL && !calendar) {
        calendar = rv_timer_start(self, 60000, 1, refresh_date, NULL);
        /* The first clock read can precede the end of startup. */
        rv_timer_start(self, 1000, 0, refresh_date, NULL);
    }
}

static void enter(const struct rv_context *ctx)
{
    (void)ctx;
    refresh_date(NULL);
    /* It fails without memory for the screen's module, and when another package
     * replaced this one since the iPod started. */
    if (is_december() && rv_ui_push(self, "recap", NULL) != RV_OK)
        rv_ui_push(self, "failed", NULL);
}

static void unload(void)
{
    rv_timer_cancel(self, &calendar);
}

static const rv_text_id dismiss[] = {RV_TEXT(dismiss)};
static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("failed", RV_TEXT_MANIFEST_NAME, RV_TEXT(failed),
                     RV_TEXT(failed_detail), dismiss, NULL),
};
static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_MAIN, 0, RV_ROW_ACTION(RV_TEXT_MANIFEST_NAME, enter),
                  .shown_by = DECEMBER, .preview = RV_PREVIEW_MUSIC),
};
static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
    .setting_changed = changed,
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &descriptor;
}
