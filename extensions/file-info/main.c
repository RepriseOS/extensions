/* SPDX-License-Identifier: GPL-3.0-only */

/* File Info in the context menus of songs, podcast and iTunes U episodes,
 * audiobooks, movies, TV episodes, video playlists and Now Playing: the item's
 * tags and file properties as a list of label and value rows.
 *
 * Based on the core's payload/file_info.c (acbb928) by lgreitis and paviro. */

#include "info.h"
#include "service.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_ui.h"
#include <stddef.h>

rv_extension_handle self;

/* The item of the newest screen another extension opened, NULL without one. */
static struct MediaItem *held;

/* The menu's item, or the one the service opened. */
static const void *item_of(const struct rv_context *ctx)
{
    return ctx->arg         ? ctx->arg
           : ctx->selection ? (const void *)ctx->selection->item
                            : NULL;
}

static int has_item(const struct rv_context *ctx)
{
    return item_of(ctx) != NULL;
}

static uint32_t count(const struct rv_context *ctx)
{
    return info_rows(item_of(ctx));
}

static const char *row(const struct rv_context *ctx, uint32_t index,
                       const char **detail)
{
    return info_row(item_of(ctx), index, detail);
}

static uint32_t first(const struct rv_context *ctx)
{
    (void)ctx;
    return 0;
}

static void release(struct MediaItem *item)
{
    if (!item)
        return;
    if (item == held)
        held = NULL;
    MediaItem_Destroy(item);
    rv_free(self, item);
}

static void released(const struct rv_context *ctx)
{
    info_release();
    release(ctx->arg);
}

/* released is not called when the extension unloads under the screen. */
static void unload(void)
{
    info_release();
    release(held);
}

static int open(void *record)
{
    struct MediaItem *item = rv_alloc(self, MediaItem_bytes);
    if (!item)
        return RV_NO_MEMORY;
    MediaItem_InitFromRecord(item, record, 0);
    int status = rv_ui_push(self, "info", item);
    if (status == RV_OK)
        held = item;
    else
        release(item);
    return status;
}

static const struct file_info_service service = {open};

static const struct rv_screen screens[] = {
    RV_SCREEN_DYNAMIC_LIST("info", RV_TEXT(file_info), count, row,
                           .layout = RV_LAYOUT_FULL, .dynamic.detail = RV_DETAIL_BELOW,
                           .dynamic.initial = first, .released = released),
};

/* Every context menu that hands over an item. */
#define ITEM_MENUS                                                                     \
    (RV_MENU_BIT(RV_MENU_SONG_CONTEXT) | RV_MENU_BIT(RV_MENU_NOW_PLAYING_CONTEXT) |    \
     RV_MENU_BIT(RV_MENU_PODCAST_EPISODE_CONTEXT) |                                    \
     RV_MENU_BIT(RV_MENU_ITUNES_U_EPISODE_CONTEXT) |                                   \
     RV_MENU_BIT(RV_MENU_AUDIOBOOK_CONTEXT) | RV_MENU_BIT(RV_MENU_MOVIE_CONTEXT) |     \
     RV_MENU_BIT(RV_MENU_TV_EPISODE_CONTEXT) |                                         \
     RV_MENU_BIT(RV_MENU_VIDEO_PLAYLIST_CONTEXT))

static const struct rv_menu_entry entries[] = {
    RV_MENUS_ENTRY(ITEM_MENUS, 0, RV_ROW_PUSH(RV_TEXT(file_info), "info"),
                   .available = has_item),
};

RV_DESCRIPTOR(extension, RV_SCREENS(screens), RV_ENTRIES(entries), .unload = unload,
              .service = &service);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
