/* SPDX-License-Identifier: GPL-3.0-only */

/* Chapter rows read from Apple's MediaItem, and the two ways a chosen chapter
 * plays: a seek of the playing track, or Apple's audiobook chapter start for
 * an episode list row. */

#include "chapters.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_media.h"

extern rv_extension_handle self;

/* The native string the last title lives in, and the texts of a row without
 * one: "Chapter 4294967295" and a start of at most "1193:02:47". */
static struct {
    uint32_t title[NativeString_bytes / 4];
    uint8_t title_live;
    char label[20];
    char start[12];
} chapters;

static struct MediaItem *media(const void *item)
{
    return (struct MediaItem *)item;
}

uint32_t chapters_count(const void *item)
{
    if (!rv_item_valid(item) || MediaItem_HasKind8062(media(item)))
        return 0;
    uint32_t count = MediaItem_GetChapterCount(media(item));
    return count <= INT32_MAX ? count : 0;
}

void chapters_release(void)
{
    if (chapters.title_live)
        NativeString_Destroy((struct NativeString *)chapters.title);
    chapters.title_live = 0;
}

/* The name of the chapter playing at `ms`, for an item that has chapters.
 * MediaItem_GetChapterTitleAt swaps the bytes of a name over its full length in a
 * stack buffer: a name over ChapterTitle_MaxLength ends in random characters, and one
 * over ChapterTitle_MaxSafeLength overwrites the stack. */
static const char *title_at(const void *item, uint32_t ms, struct NativeString *title)
{
    const uint8_t *record = RV_FIELD(item, MediaItem_record, const uint8_t *);
    const uint8_t *extension = RV_FIELD(record, MediaRecord_extension, const uint8_t *);
    struct ChapterData *data =
        RV_FIELD(extension, SongRecordExtension_chapter_data, struct ChapterData *);
    /* A character count, then the text, both big-endian. */
    uint16_t name[1 + ChapterTitle_MaxSafeLength] = {0};
    if (ChapterData_CopyName(data, (int)ms, 0, sizeof name, name))
        return NULL;
    uint32_t count = __builtin_bswap16(name[0]);
    if (count > ChapterTitle_MaxSafeLength)
        count = ChapterTitle_MaxSafeLength;
    for (uint32_t i = 1; i <= count; i++)
        name[i] = __builtin_bswap16(name[i]);
    NativeString_AssignUtf16(title, name + 1, (int)count);
    return NativeString_GetUtf8(title);
}

const char *chapters_row(const void *item, uint32_t index, const char **start)
{
    chapters_release();
    *start = NULL;
    if (index >= chapters_count(item))
        return "";
    uint32_t ms = MediaItem_GetChapterStartMs(media(item), index);
    rv_format_duration(chapters.start, sizeof chapters.start, ms / 1000);
    *start = chapters.start;
    struct NativeString *title = (struct NativeString *)chapters.title;
    NativeString_InitEmpty(title);
    chapters.title_live = 1;
    const char *text = title_at(item, ms, title);
    if (text && *text)
        return text;
    rv_format(chapters.label, sizeof chapters.label, rv_text(self, RV_TEXT(chapter_n)),
              (unsigned long)index + 1);
    return chapters.label;
}

/* Chapter `index`'s start in `item` into *ms; 0 when the chapter is gone or
 * starts at or past the end. */
static int start_of(const void *item, uint32_t index, uint32_t *ms)
{
    if (index >= chapters_count(item))
        return 0;
    *ms = MediaItem_GetChapterStartMs(media(item), index);
    return *ms < rv_media_item_number(item, RV_MEDIA_NUMBER_DURATION_MS);
}

uint32_t chapters_current(const void *item)
{
    uint32_t current[MediaItem_bytes / 4];
    int index = 0;
    void *player = rv_player_lock();
    rv_player_current(player, media(current));
    if (chapters_count(current) && rv_item_same(current, item))
        index = MediaItem_GetChapterIndexAt(media(current),
                                            MediaPlayer_GetPosition(player));
    rv_player_unlock(player);
    MediaItem_Destroy(media(current));
    return index > 0 ? (uint32_t)index : 0;
}

void chapters_seek(const void *item, uint32_t index)
{
    uint32_t current[MediaItem_bytes / 4];
    uint32_t ms;
    void *player = rv_player_lock();
    rv_player_current(player, media(current));
    if (rv_item_same(current, item) && start_of(current, index, &ms))
        MediaPlayer_Seek(player, ms);
    rv_player_unlock(player);
    MediaItem_Destroy(media(current));
}

void chapters_play(void *list, int32_t row, const void *item, uint32_t index)
{
    void *model = LibraryModelRef_Get((uint8_t *)list + MediaListController_model);
    if (row < 0 || !model)
        return;
    uint32_t selected[MediaItem_bytes / 4];
    rv_model_item(model, row, media(selected));
    uint32_t ms;
    int ok = rv_item_same(selected, item) && start_of(selected, index, &ms);
    MediaItem_Destroy(media(selected));
    if (!ok)
        return;
    /* As AudiobookChapters_SelectRow: Now Playing reads and removes the start
     * time when it activates after PlayRow. */
    rv_player_stop();
    uint32_t key[CppString_bytes / 4];
    CppString_Init(key, "NowPlayingStartTime");
    NavigatorProperties_SetInteger(NavigatorProperties, key, &ms);
    CppString_Destroy(key);
    MediaListController_PlayRow(list, row, 0, UINT32_MAX);
}
