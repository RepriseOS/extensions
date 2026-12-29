/* SPDX-License-Identifier: GPL-3.0-only */

/* Music Recap: its row on the main menu in December. The screen it opens is in
 * screen.c. */

#include "rv_api.h"
#include "rv_ui.h"
#include "today.h"

static rv_extension_handle self;

static int in_december(const struct rv_context *ctx)
{
    (void)ctx;
    return recap_today().month == 12;
}

/* The core asks for the row again when a minute starts another month. */
static void event(uint32_t event, uint32_t value)
{
    static uint8_t month;
    uint8_t now = recap_today().month;
    (void)event;
    (void)value;
    if (now != month)
        rv_ui_refresh(self, NULL);
    month = now;
}

static void enter(const struct rv_context *ctx)
{
    /* It fails without memory for the screen's module, and when another package
     * replaced this one since the iPod started. */
    if (in_december(ctx) && rv_ui_push(self, "recap", NULL) != RV_OK)
        rv_ui_push(self, "failed", NULL);
}

static const rv_text_id dismiss[] = {RV_TEXT(dismiss)};
static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("failed", RV_TEXT_MANIFEST_NAME, RV_TEXT(failed),
                     RV_TEXT(failed_detail), dismiss, NULL),
};
static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_MAIN, 0, RV_ROW_ACTION(RV_TEXT_MANIFEST_NAME, enter),
                  .available = in_december, .preview = RV_PREVIEW_MUSIC),
};
RV_DESCRIPTOR(descriptor, .event = event, RV_SCREENS(screens), RV_ENTRIES(entries));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &descriptor;
}
