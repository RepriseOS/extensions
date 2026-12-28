/* SPDX-License-Identifier: GPL-3.0-only */

/* Library Sorting knows the labels of an order it made. In Apple's order the rows come
 * from the tracks by artist, then from the compilations by album. The computer sorts
 * these tracks and stores the letter each part starts at, B for The Beatles. One pass
 * over the tracks gives the letters to the rows. Without a stored order the firmware
 * compares the whole names, and so do the labels. Rows in another order get no label. */

#include "labels.h"
#include "../album-artists/service.h"
#include "../library-sorting/service.h"
#include "osos-2.0.5.h"
#include "rv_api.h"

struct album {
    uint32_t token, artist, display_artist, artwork, tracks, flags;
};

_Static_assert(sizeof(struct album) == AlbumGroup_bytes, "AlbumGroup");

enum {
    RUNS = 160,
    /* A step ends here inside a longer group. The firmware places the covers in 16.16
     * fixed point, 15 units apart. About 2184 rows overflow, and no cover is left. */
    MOST_ROWS = 500,
    ALONE = AlbumGroupFlags_Compilation | AlbumGroupFlags_PlaceholderAlbum,
};

static struct {
    void *browser, *list;
    const struct album *rows;
    uint32_t count, sum;
    unsigned runs; /* 0 without letters from the computer */
    int unknown;   /* the rows are in an order of neither */
} now;

/* The rows from `row` on have `label`, up to the next run. */
static struct run {
    uint32_t row, label;
} runs[RUNS];

/* Library Sorting's label of a row, 0 for an order of Apple's. */
static int sorted_label(uint32_t row, uint16_t *counted)
{
    const struct library_sorting_service *sorting =
        (rv_extension_service)(LIBRARY_SORTING_ID);
    return sorting && sorting->jump_label(now.browser, (int)row, counted);
}

static uint32_t classify(const uint16_t *text, uint32_t units)
{
    _Alignas(uint32_t) uint8_t storage[NativeString_bytes];
    struct NativeString *string = (struct NativeString *)storage;
    NativeString_InitEmpty(string);
    NativeString_AssignUtf16(string, text, (int)units);
    uint32_t label = QuickScroll_ClassifyLabel(string);
    NativeString_Destroy(string);
    return label;
}

static uint32_t classify_token(unsigned cache, uint32_t token)
{
    uint8_t *track_data = RV_FIELD(MediaBrowser_GetOwner(now.browser),
                                   MediaBrowser_track_data, uint8_t *);
    void *text = NULL;
    uint32_t bytes = 0, label = LABEL_NONE;
    if (!track_data || !token)
        return label;
    TrackData_AcquireStringCaches(track_data);
    if (!StringCache_GetTokenView(track_data + cache, token, &text, &bytes) && bytes)
        label = classify(text, bytes / 2);
    TrackData_ReleaseStringCaches(track_data);
    return label;
}

static int is_compilation(const void *record)
{
    return !!(RV_FIELD(record, MediaRecord_flags_15, uint8_t) &
              MediaRecordFlags15_Compilation);
}

static int belongs_to(const struct album *row, const void *record,
                      const struct album_artists_service *artists)
{
    if (row->token != RV_FIELD(record, MediaRecord_album, uint32_t))
        return 0;
    if (row->flags & AlbumGroupFlags_Compilation)
        return 1;
    uint32_t artist = artists ? artists->album_key(record) : 0;
    return row->artist ==
           (artist ? artist : RV_FIELD(record, MediaRecord_artist, uint32_t));
}

/* The firmware makes the rows from `row` to `end` in the order `mode` lists the tracks.
 * So the next row without a letter belongs to the next track of its album. The rows are
 * not from this order when a row is left over: 0 then. */
static int add_runs(uint32_t row, uint32_t end, unsigned mode)
{
    const uint8_t *root = RV_FIELD(now.list, MediaList_root, const uint8_t *);
    uint32_t tracks = root ? RV_FIELD(root, MediaEntry_groups, uint32_t) : 0;
    const uint8_t *order = RV_FIELD(
        now.list, MediaList_order_index + mode * sizeof(void *), const uint8_t *);
    /* A count, then a letter and the track it starts at for each. */
    const uint32_t *jump = RV_FIELD(
        now.list, MediaList_jump_index + mode * sizeof(void *), const uint32_t *);
    if (row == end)
        return 1;
    if (!order || RV_FIELD(order, MediaOrder_count, uint32_t) != tracks || !jump ||
        !jump[0] || jump[2])
        return 0;
    const struct album_artists_service *artists =
        (rv_extension_service)(ALBUM_ARTISTS_ID);
    int compilations = mode == MediaOrderMode_Album;
    uint32_t part = 0, letter = 0, label = 0;
    for (uint32_t track = 0; track < tracks && row < end; track++) {
        while (part + 1 < jump[0] && jump[2 * part + 4] <= track)
            part++;
        const struct MediaEntry *entry =
            MediaList_GetEntryByOrderIndex(now.list, (int)mode, 0, track);
        const void *record =
            entry ? RV_FIELD(entry, MediaEntry_song_record, const void *) : NULL;
        if (!record || is_compilation(record) != compilations ||
            !belongs_to(&now.rows[row], record, artists))
            continue;
        if (!label || letter != jump[2 * part + 1]) {
            letter = jump[2 * part + 1];
            uint16_t text = (uint16_t)letter;
            label = letter ? classify(&text, 1) : LABEL_NONE;
        }
        if (!now.runs || runs[now.runs - 1].label != label || row == 0) {
            if (now.runs == RUNS)
                return 0;
            runs[now.runs++] = (struct run){row, label};
        }
        row++;
    }
    now.unknown = row != end;
    return !now.unknown;
}

static void find_runs(void)
{
    uint32_t alone = 0, end = now.count;
    uint16_t counted[5];
    now.runs = 0;
    now.unknown = 0;
    if (!now.list || !now.count || sorted_label(0, counted))
        return;
    while (alone < now.count && !(now.rows[alone].flags & ALONE))
        alone++;
    while (end > alone && (now.rows[end - 1].flags & AlbumGroupFlags_PlaceholderAlbum))
        end--;
    if (!add_runs(0, alone, MediaOrderMode_Artist) ||
        !add_runs(alone, end, MediaOrderMode_Album))
        now.runs = 0;
}

uint32_t labels_open(void *browser)
{
    const struct album *rows = RV_FIELD(browser, MediaBrowser_albums, void *);
    const struct album *end = RV_FIELD(browser, MediaBrowser_albums_end, void *);
    void *list = RV_FIELD(browser, MediaBrowser_list, void *);
    uint32_t count = (uint32_t)(end - rows), sum = 0;
    for (uint32_t i = 0; i < count; i++)
        sum = (sum ^ rows[i].token ^ rows[i].artist << 16) * 0x01000193u;
    if (now.browser == browser && now.list == list && now.rows == rows &&
        now.count == count && now.sum == sum)
        return count;
    now.browser = browser;
    now.list = list;
    now.rows = rows;
    now.count = count;
    now.sum = sum;
    find_runs();
    return count;
}

uint32_t label_of(uint32_t row)
{
    uint16_t counted[5];
    if (sorted_label(row, counted)) {
        if (counted[0] != 4)
            return classify(counted + 1, counted[0]);
        uint32_t year = 0;
        for (unsigned i = 1; i <= 4; i++)
            year = year * 10 + counted[i] - '0';
        return LABEL_YEAR + year;
    }
    const struct album *album = &now.rows[row];
    if (now.unknown || album->flags & AlbumGroupFlags_PlaceholderAlbum)
        return LABEL_NONE;
    if (now.runs) {
        unsigned low = 0, high = now.runs;
        while (high - low > 1) {
            unsigned middle = (low + high) / 2;
            if (runs[middle].row <= row)
                low = middle;
            else
                high = middle;
        }
        return runs[low].label;
    }
    return album->flags & AlbumGroupFlags_Compilation
               ? classify_token(TrackData_album_cache, album->token)
               : classify_token(TrackData_artist_cache, album->artist);
}

uint32_t labels_step(uint32_t from, int direction)
{
    int count = (int)now.count, row = (int)from, steps = MOST_ROWS;
    uint32_t label = label_of(from);
    if (direction < 0 && row) {
        uint32_t before = label_of(from - 1);
        if (before != label) {
            label = before;
            row--;
            if (label == LABEL_NONE)
                return (uint32_t)row;
        }
    }
    /* A letter can come again, with the compilations after the artists. So each row
     * counts. */
    while (steps-- && row + direction >= 0 && row + direction < count) {
        uint32_t next = label_of((uint32_t)(row + direction));
        if (next != label)
            return (uint32_t)(direction < 0 ? row : row + direction);
        row += direction;
    }
    return (uint32_t)row;
}
