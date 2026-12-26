/* SPDX-License-Identifier: GPL-3.0-only */

/* Chapters in the Now Playing, podcast and iTunes U episode context menus: the item's
 * chapter titles and start times. Choosing one seeks the playing track there,
 * or plays the episode from it. */

#include "chapters.h"
#include "rv_api.h"
#include "rv_ui.h"
#include <stddef.h>

/* NULL when nothing plays. */
static const void *item_of(const struct rv_context *ctx)
{
    return ctx->selection ? ctx->selection->item : NULL;
}

static int has_chapters(const struct rv_context *ctx)
{
    return chapters_count(item_of(ctx)) != 0;
}

static uint32_t count(const struct rv_context *ctx)
{
    return chapters_count(item_of(ctx));
}

static const char *row(const struct rv_context *ctx, uint32_t index,
                       const char **detail)
{
    return chapters_row(item_of(ctx), index, detail);
}

static int select(const struct rv_context *ctx, uint32_t index)
{
    if (ctx->list)
        chapters_play(ctx->list, ctx->row, item_of(ctx), index);
    else
        chapters_seek(item_of(ctx), index);
    return 1;
}

static uint32_t initial(const struct rv_context *ctx)
{
    return ctx->list ? 0 : chapters_current(item_of(ctx));
}

static void released(const struct rv_context *ctx)
{
    (void)ctx;
    chapters_release();
}

static const struct rv_screen screens[] = {
    RV_SCREEN_DYNAMIC_LIST("chapters", RV_TEXT(chapters), count, row,
                           .dynamic.select = select, .layout = RV_LAYOUT_FULL,
                           .dynamic.detail = RV_DETAIL_BESIDE,
                           .dynamic.initial = initial, .released = released),
};

/* The context menus of an item that can have chapters. */
#define CHAPTER_MENUS                                                                  \
    (RV_MENU_BIT(RV_MENU_NOW_PLAYING_CONTEXT) |                                        \
     RV_MENU_BIT(RV_MENU_PODCAST_EPISODE_CONTEXT) |                                    \
     RV_MENU_BIT(RV_MENU_ITUNES_U_EPISODE_CONTEXT))

static const struct rv_menu_entry entries[] = {
    RV_MENUS_ENTRY(CHAPTER_MENUS, 0, RV_ROW_PUSH(RV_TEXT(chapters), "chapters"),
                   .available = has_chapters),
};

RV_DESCRIPTOR(extension, RV_SCREENS(screens), RV_ENTRIES(entries));

rv_extension_handle self;

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
