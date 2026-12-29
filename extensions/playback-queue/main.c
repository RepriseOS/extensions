/* SPDX-License-Identifier: GPL-3.0-only */

/* Play Next and Play Last in music and audio podcast episode context menus,
 * and Up Next: pending items in Music, the Main menu and the
 * Now Playing context menu.
 *
 * Up Next is based on the core's payload/up_next.c (e501359) by Alex Ball. */

#include "queue.h"
#include "../file-info/service.h"
#include "../song-covers/service.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_events.h"
#include "rv_media.h"
#include "rv_menus.h"
#include "rv_player.h"
#include "rv_ui.h"
#include <stddef.h>

#define KEY_IN_MUSIC 1 /* Settings > Music Menu and Main Menu flip these two */
#define KEY_IN_MAIN 2

rv_extension_handle self;

static void add(const struct rv_context *ctx, uint32_t at)
{
    (void)!rv_queue_insert(self, ctx->selection, at, 0, 0, NULL);
}

static void play_next(const struct rv_context *ctx)
{
    add(ctx, RV_QUEUE_NEXT);
}

static void play_last(const struct rv_context *ctx)
{
    add(ctx, RV_QUEUE_END);
}

static int available(const struct rv_context *ctx)
{
    (void)ctx;
    return queue_editable();
}

static int can_add(const struct rv_context *ctx)
{
    (void)ctx;
    return queue_can_add();
}

/* Videos, audiobooks and iTunes U stay out of the queue. */
static int can_add_item(const struct rv_context *ctx)
{
    struct MediaItem *item =
        ctx->selection ? rv_media_item(ctx->selection->item) : NULL;
    return item && !MediaItem_HasKind200000(item) && !MediaItem_HasKind8(item) &&
           !MediaItem_HasKind8062(item) && queue_can_add();
}

static int upcoming(const struct rv_context *ctx)
{
    (void)ctx;
    return queue_rows() != 0;
}

/* Up Next */

static char title[128], artist[128];
static uint32_t queue_views;

/* The queue is watched while Up Next is open. */
static void watch(int on)
{
    rv_event_listen(self, RV_EVENT_BIT(RV_EVENT_QUEUE) | RV_EVENT_BIT(RV_EVENT_LIBRARY),
                    on);
}

static void event(uint32_t event, uint32_t value)
{
    (void)event;
    (void)value;
    if (queue_changed())
        rv_ui_refresh(self, "queue");
}

static void setting_changed(uint16_t key)
{
    if (key == RV_SETTING_KEY_ALL)
        watch(queue_views != 0);
}

static void queue_opened(const struct rv_context *ctx)
{
    (void)ctx;
    if (queue_views++)
        return;
    watch(1);
    queue_changed();
}

static void queue_closed(const struct rv_context *ctx)
{
    (void)ctx;
    if (--queue_views)
        return;
    watch(0);
}

static const struct song_covers_list covers = {queue_rows, queue_item};

static uint32_t song_count(const struct rv_context *ctx)
{
    const struct song_covers_service *song_covers =
        rv_extension_service(SONG_COVERS_ID);
    if (song_covers)
        song_covers->show(&covers, ctx->controller);
    return queue_rows();
}

static const char *song_row(const struct rv_context *ctx, uint32_t index,
                            const char **detail)
{
    (void)ctx;
    queue_text(index, 0, title, sizeof title);
    queue_text(index, 1, artist, sizeof artist);
    *detail = artist;
    return title;
}

static uint32_t song_first(const struct rv_context *ctx)
{
    (void)ctx;
    return 0;
}

static int song_select(const struct rv_context *ctx, uint32_t index)
{
    queue_play(index);
    void *created = ControllerRegistry_InvokeControllerFactory(
        UI_GetControllerRegistry(), "TMediaNowPlayingCntlr", "TMediaNowPlayingCntlr");
    if (created)
        rv_controller_push(ctx->controller, created);
    rv_ui_highlight(self, "queue", 0);
    return 0;
}

static int can_remove(const struct rv_context *ctx)
{
    return queue_capture(ctx->row);
}

static int can_move_up(const struct rv_context *ctx)
{
    return ctx->row > 0 && can_remove(ctx);
}

static int can_move_down(const struct rv_context *ctx)
{
    return can_remove(ctx) && (uint32_t)ctx->row + 1 < queue_rows();
}

static void move(const struct rv_context *ctx, enum queue_step step)
{
    (void)ctx;
    queue_move(step);
    rv_ui_refresh(self, "queue");
}

static void move_top(const struct rv_context *ctx)
{
    move(ctx, QUEUE_TOP);
}

static void move_up(const struct rv_context *ctx)
{
    move(ctx, QUEUE_UP);
}

static void move_down(const struct rv_context *ctx)
{
    move(ctx, QUEUE_DOWN);
}

static void move_bottom(const struct rv_context *ctx)
{
    move(ctx, QUEUE_BOTTOM);
}

static void remove_song(const struct rv_context *ctx)
{
    queue_remove();
    rv_ui_refresh(self, "queue");
    rv_ui_highlight(self, "queue", ctx->row > 0 ? (uint32_t)ctx->row - 1 : 0);
}

/* Browse Album, Artist and Compilation as the stock song list offers them:
 * not for audiobooks, videos, iTunes U or records with flag 8F01, and a
 * compilation with preference 0x60bc set gets Browse Compilation in place
 * of the other two. The name goes to the navigator as
 * the pending selection; the stock menus follow it down from the main
 * screen. */
enum browse { BROWSE_NONE, BROWSE_ALBUM_ARTIST, BROWSE_COMPILATION };

static enum browse browse_kind(const struct rv_context *ctx)
{
    void *record = queue_capture(ctx->row) ? queue_record() : NULL;
    if (!record)
        return BROWSE_NONE;
    struct rv_media_item storage;
    struct MediaItem *item =
        MediaItem_InitFromRecord(rv_media_item(&storage), record, 0);
    enum browse kind = BROWSE_NONE;
    if (!MediaItem_HasRecordFlag8F01(item) && !MediaItem_HasKind200000(item) &&
        !MediaItem_HasKind8(item) && !MediaItem_HasKind8062(item)) {
        void *preferences = PreferencesService_Get();
        kind = MediaItem_IsCompilation(item) && preferences &&
                       PreferencesService_Get60BC(preferences)
                   ? BROWSE_COMPILATION
                   : BROWSE_ALBUM_ARTIST;
    }
    return kind;
}

static int can_browse_pair(const struct rv_context *ctx)
{
    return browse_kind(ctx) == BROWSE_ALBUM_ARTIST;
}

static int can_browse_compilation(const struct rv_context *ctx)
{
    return browse_kind(ctx) == BROWSE_COMPILATION;
}

/* ARM: Runtime_OperatorNew returns with mov pc, lr. The screen that takes
 * the selection deletes the copy. */
RV_ARM static void request(const char *key, const struct NativeString *name)
{
    struct NativeString *copy = Runtime_OperatorNew(NativeString_bytes);
    if (!copy)
        return;
    NativeString_InitCopy(copy, name);
    _Alignas(uint32_t) uint8_t storage[CppString_bytes];
    CppString_Init(storage, key);
    NavigatorProperties_SetPointer(NavigatorProperties, storage, copy);
    CppString_Destroy(storage);
}

static void browse(const char *key, int artist)
{
    void *record = queue_record();
    if (!record)
        return;
    struct rv_media_item storage;
    _Alignas(uint32_t) uint8_t text[NativeString_bytes];
    struct MediaItem *item =
        MediaItem_InitFromRecord(rv_media_item(&storage), record, 0);
    struct NativeString *name = (struct NativeString *)text;
    NativeString_InitEmpty(name);
    if (artist)
        MediaItem_GetArtist(item, name);
    else
        MediaItem_GetAlbum(item, name);
    request(key, name);
    Navigator_PopToMainScreenOnly();
    NativeString_Destroy(name);
}

static void browse_album(const struct rv_context *ctx)
{
    (void)ctx;
    browse("SelectAlbum", 0);
}

static void browse_artist(const struct rv_context *ctx)
{
    (void)ctx;
    browse("SelectArtist", 1);
}

static void browse_compilation(const struct rv_context *ctx)
{
    (void)ctx;
    browse("SelectCompilation", 0);
}

static const struct file_info_service *file_info(void)
{
    return rv_extension_service(FILE_INFO_ID);
}

static int can_show_info(const struct rv_context *ctx)
{
    return file_info() && queue_capture(ctx->row);
}

static void show_info(const struct rv_context *ctx)
{
    (void)ctx;
    const struct file_info_service *info = file_info();
    void *record = queue_record();
    if (info && record)
        info->open(record);
}

static const struct rv_context_row song_menu[] = {
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_CORE(move_to_top), move_top),
                   .available = can_move_up),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_CORE(move_up), move_up),
                   .available = can_move_up),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_CORE(move_down), move_down),
                   .available = can_move_down),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_CORE(move_to_bottom), move_bottom),
                   .available = can_move_down),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(remove), remove_song),
                   .available = can_remove),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(browse, album), browse_album),
                   .available = can_browse_pair),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(browse, artist), browse_artist),
                   .available = can_browse_pair),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(browse, compilation), browse_compilation),
                   .available = can_browse_compilation),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(file_info), show_info),
                   .available = can_show_info),
    RV_CONTEXT_ROW(RV_ROW_PUSH(RV_TEXT(clear_up_next), "clear"), .available = upcoming),
};

/* Clear is button 0. */
static int clear_chosen(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index == 0) {
        (void)!rv_queue_clear(self, 0);
        rv_ui_refresh(self, "queue");
    }
    return 1;
}

static const rv_text_id clear_buttons[] = {RV_TEXT(clear, label), RV_TEXT_CORE(cancel)};

static struct rv_screen screens[] = {
    RV_SCREEN_DYNAMIC_LIST(
        "queue", RV_TEXT(up_next), song_count, song_row, .dynamic.select = song_select,
        .layout = RV_LAYOUT_FULL, .dynamic.detail = RV_DETAIL_BELOW,
        .dynamic.initial = song_first, .dynamic.empty = RV_TEXT(no_upcoming_items),
        RV_SCREEN_CONTEXT(song_menu), .opened = queue_opened, .closed = queue_closed),
    RV_SCREEN_DIALOG("clear", RV_TEXT(up_next), RV_TEXT(clear, question),
                     RV_TEXT(clear, detail), clear_buttons, clear_chosen,
                     .dialog.initial = 1),
};

/* The menus that hand over one song, and the ones that hand over an album or
 * artist. */
#define ITEM_MENUS                                                                     \
    (RV_MENU_BIT(RV_MENU_SONG_CONTEXT) | RV_MENU_BIT(RV_MENU_PODCAST_EPISODE_CONTEXT))
#define SELECTION_MENUS                                                                \
    (RV_MENU_BIT(RV_MENU_ALBUM_CONTEXT) | RV_MENU_BIT(RV_MENU_ARTIST_CONTEXT))

static const struct rv_menu_entry entries[] = {
    RV_MENUS_ENTRY(ITEM_MENUS, 0, RV_ROW_ACTION(RV_TEXT(play_next), play_next),
                   .available = can_add_item),
    RV_MENUS_ENTRY(ITEM_MENUS, 0, RV_ROW_ACTION(RV_TEXT(play_last), play_last),
                   .available = can_add_item),
    RV_MENUS_ENTRY(SELECTION_MENUS, 0, RV_ROW_ACTION(RV_TEXT(play_next), play_next),
                   .available = can_add),
    RV_MENUS_ENTRY(SELECTION_MENUS, 0, RV_ROW_ACTION(RV_TEXT(play_last), play_last),
                   .available = can_add),
    RV_MENU_ENTRY(RV_MENU_NOW_PLAYING_CONTEXT, 0,
                  RV_ROW_PUSH(RV_TEXT(up_next), "queue"), .available = available),
    RV_MENU_ENTRY(RV_MENU_NOW_PLAYING_CONTEXT, 0,
                  RV_ROW_PUSH(RV_TEXT(clear_up_next), "clear"), .available = upcoming),
    RV_MENU_ENTRY(RV_MENU_MUSIC, RV_MUSIC_AUDIOBOOKS,
                  RV_ROW_PUSH(RV_TEXT(up_next), "queue"), .shown_by = KEY_IN_MUSIC),
    RV_MENU_ENTRY(RV_MENU_MAIN, RV_MAIN_AUDIOBOOKS,
                  RV_ROW_PUSH(RV_TEXT(up_next), "queue"), .shown_by = KEY_IN_MAIN,
                  .preview = RV_PREVIEW_MUSIC),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_IN_MUSIC, 0, 1),
    RV_SETTING_BOOL(KEY_IN_MAIN, 0, 0),
};

/* Song Covers can load after this extension. */
static void ready(void)
{
    if (rv_extension_service(SONG_COVERS_ID))
        screens[0].dynamic.detail = RV_DETAIL_BELOW_COVER;
}

RV_DESCRIPTOR(extension, RV_SETTINGS(settings), RV_SCREENS(screens),
              RV_ENTRIES(entries), .setting_changed = setting_changed, .event = event,
              .ready = ready);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
