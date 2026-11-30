/* SPDX-License-Identifier: GPL-3.0-only */

/* Extension Info: Settings > Extensions, after Legal, opens the list of the
 * installed extensions (browse.c, loaded while one of its screens is open).
 * The row's pane counts them: "4 Installed". */

#include "reprise.h"
#include "rv_api.h"
#include "rv_menus.h"
#include "rv_ui.h"

static const struct rv_api *api;

static const char *installed(const struct rv_context *ctx)
{
    (void)ctx;
    static char caption[24];
    if (!reprise_extension_count)
        return "";
    uint32_t n =
        api->format_number(caption, sizeof caption, (reprise_extension_count)());
    const char *suffix = " Installed";
    while (*suffix && n + 1 < sizeof caption)
        caption[n++] = *suffix++;
    caption[n] = 0;
    return caption;
}

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(
        RV_MENU_SETTINGS, RV_SETTINGS_LEGAL, RV_ROW_PUSH("Extensions", "extensions"),
        .pane = RV_PANE(.caption_text = installed, .bitmap = RV_BITMAP("extensions"))),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(const struct rv_api *core,
                                            rv_extension_handle handle)
{
    (void)handle;
    api = core;
    return &extension;
}
