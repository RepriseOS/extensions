/* SPDX-License-Identifier: GPL-3.0-only */

/* Cover Grid: a row in Music and on the main menu that opens the grid on
 * Cover Flow's library query, music-only album groups sorted by artist. */

#include "geometry.h"
#include "shared.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_menus.h"
#include "rv_ui.h"
#include <stddef.h>

static rv_extension_handle self;

/* The grid reopens on the last album while it exists; the screen module
 * unloads after the grid closes, so the selection lives here. */
static struct grid_link link;

static void release(void)
{
    if (link.pending_reference)
        LibraryModelRef_Release(&link.pending_reference);
    link.pending_reference = NULL;
}

static void open_grid(const struct rv_context *ctx)
{
    void *menu = ctx->controller;
    /* Cover Flow's handler raises the artwork preview first; the query returns
     * the album count, 0 for a library without music. */
    RV_FIELD(menu, MainMediaMenu_preview_kind, uint8_t) = 1;
    if (!MainMediaMenu_ConfigureLibraryBrowser(
            menu, MediaKind_Music, 0, 1, LibraryGrouping_Albums, LibrarySort_Artist, 0))
        return;
    void *model = LibraryBrowser_Create(0);
    if (!model)
        return;
    LibraryModelRef_Init(&link.pending_reference, model, 0);
    if (link.selected >= grid_album_count(model))
        link.selected = link.top = 0;
    link.top = grid_top_row(link.top, link.selected);
    rv_ui_push(self, "grid", &link);
    release();
}

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_MUSIC, RV_MUSIC_COVER_FLOW,
                  RV_ROW_ACTION(RV_TEXT(cover_grid), open_grid),
                  .shown_by = KEY_IN_MUSIC),
    RV_MENU_ENTRY(RV_MENU_MAIN, RV_MAIN_COVER_FLOW,
                  RV_ROW_ACTION(RV_TEXT(cover_grid), open_grid),
                  .shown_by = KEY_IN_MAIN, .preview = RV_PREVIEW_MUSIC),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_IN_MUSIC, RV_TEXT(cover_grid_in_music), 1),
    RV_SETTING_BOOL(KEY_IN_MAIN, RV_TEXT(cover_grid_in_main_menu), 0),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .unload = release,
    RV_SETTINGS(settings),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
