/* SPDX-License-Identifier: GPL-3.0-only */

/* Extensions: Settings > Extensions, after Legal, opens the list of the
 * installed extensions (browse.c, loaded while one of its screens is open).
 * The row's pane counts them: "4 Installed". Settings > About shows the same
 * number (about.c). */

#include "about.h"
#include "reprise.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_ui.h"
#include "../shared/fill_text.h"

static rv_extension_handle self;

static const char *installed(const struct rv_context *ctx)
{
    (void)ctx;
    static char caption[32];
    char number[16];
    if (!reprise_extension_count)
        return "";
    rv_format_number(number, sizeof number, (reprise_extension_count)());
    fill_text(caption, sizeof caption, rv_text(self, RV_TEXT(installed)), number);
    return caption;
}

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(
        RV_MENU_SETTINGS, RV_SETTINGS_LEGAL,
        RV_ROW_PUSH(RV_TEXT(extensions), "extensions"),
        .pane = RV_PANE(.caption_text = installed, .bitmap = RV_BITMAP("extensions"))),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    about_start(handle);
    return &extension;
}
