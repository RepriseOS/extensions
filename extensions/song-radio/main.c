/* SPDX-License-Identifier: GPL-3.0-only */
#include "player.h"
#include "rv_api.h"
#include "rv_ui.h"

static int can_start(const struct rv_context *ctx)
{
    return song_radio_can_start(ctx->item);
}

static void start(const struct rv_context *ctx)
{
    enum song_radio_result result = song_radio_start(ctx->item);
    if (result != SONG_RADIO_STARTED)
        rv_ui_push(ctx->self, result == SONG_RADIO_EMPTY ? "empty" : "unavailable", NULL);
}

static const rv_text_id buttons[] = {RV_TEXT(ok)};

static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("empty", RV_TEXT(title), RV_TEXT(empty), RV_TEXT(try_another),
                     buttons, NULL),
    RV_SCREEN_DIALOG("unavailable", RV_TEXT(title), RV_TEXT(unavailable),
                     RV_TEXT(try_again), buttons, NULL),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_NOW_PLAYING_CONTEXT, 0,
                  RV_ROW_ACTION(RV_TEXT(start), start), .available = can_start),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    (void)handle;
    return &extension;
}
