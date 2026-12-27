/* SPDX-License-Identifier: GPL-3.0-only */

/* Music Recap: its row on the main menu in December. The screen it opens is in
 * screen.c. */

#include "rv_api.h"
#include "rv_ui.h"
#include "today.h"

static rv_extension_handle self;

enum { DECEMBER = 1 };
static const struct rv_setting settings[] = {RV_SETTING_BOOL(DECEMBER, 0, 0)};

static int is_december(void)
{
    return recap_today().month == 12;
}

static void refresh_date(void)
{
    int december = is_december();
    if (rv_setting_int_get(self, DECEMBER) != december)
        rv_setting_int_set(self, DECEMBER, december);
}

static void changed(uint16_t key)
{
    (void)key;
    refresh_date();
}

/* The first minute comes once the startup is over. */
static void event(uint32_t event, uint32_t value)
{
    (void)event;
    (void)value;
    refresh_date();
}

static void enter(const struct rv_context *ctx)
{
    (void)ctx;
    refresh_date();
    /* It fails without memory for the screen's module, and when another package
     * replaced this one since the iPod started. */
    if (is_december() && rv_ui_push(self, "recap", NULL) != RV_OK)
        rv_ui_push(self, "failed", NULL);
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
RV_DESCRIPTOR(descriptor, .setting_changed = changed, .event = event,
              RV_SETTINGS(settings), RV_SCREENS(screens), RV_ENTRIES(entries));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &descriptor;
}
