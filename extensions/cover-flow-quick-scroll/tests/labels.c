/* SPDX-License-Identifier: GPL-3.0-only */

/* The letters of the rows and the steps between groups. */

#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "../labels.c"

enum { MOST = 900 };

static uint64_t browser_words[0x2000 / 8], list_words[0x1000 / 8], owner[0x4000 / 8];
static uint64_t root_words[16], order_words[2][16], entries[MOST][16];
static uint8_t records[MOST][0x100];
static uint32_t jumps[2][64];
static struct album rows[MOST];
static uint32_t tracks;
static int order_of_tracks[2][MOST]; /* by mode: album, artist */
static uint16_t sorted[MOST];        /* Library Sorting's, 0 for Apple's order */
static int sorted_by_year, has_sorting;
static const char *texts[64];

static int walked;

void *MediaBrowser_GetOwner(void *b)
{
    (void)b;
    return owner;
}

void TrackData_AcquireStringCaches(void *t)
{
    (void)t;
}

void TrackData_ReleaseStringCaches(void *t)
{
    (void)t;
}

int StringCache_GetTokenView(void *cache, uint32_t token, void **data, uint32_t *bytes)
{
    static uint16_t text[32];
    (void)cache;
    if (token >= 64 || !texts[token])
        return -1;
    unsigned n = 0;
    for (; texts[token][n]; n++)
        text[n] = (uint8_t)texts[token][n];
    *data = text;
    *bytes = n * 2;
    return 0;
}

static uint16_t first;

struct NativeString *NativeString_InitEmpty(struct NativeString *s)
{
    first = 0;
    return s;
}

void NativeString_AssignUtf16(struct NativeString *s, const uint16_t *t, int n)
{
    (void)s;
    first = n ? *t : 0;
}

struct NativeString *NativeString_Destroy(struct NativeString *s)
{
    return s;
}

uint32_t QuickScroll_ClassifyLabel(const struct NativeString *s)
{
    (void)s;
    if (first >= 'a' && first <= 'z')
        return first - 32u;
    if (first >= 'A' && first <= 'Z')
        return first;
    return !first || first >= 0x2e80 ? '!' : '#';
}

struct MediaEntry *MediaList_GetEntryByOrderIndex(struct MediaList *l, int mode,
                                                  uint32_t reverse, uint32_t index)
{
    (void)l;
    assert(!reverse && index < tracks);
    walked++;
    return (struct MediaEntry *)(void *)
        entries[order_of_tracks[mode == MediaOrderMode_Artist][index]];
}

static int jump_label(void *b, int index, uint16_t *counted)
{
    assert(b == browser_words);
    if (!sorted[0] && !sorted_by_year)
        return 0;
    if (sorted_by_year && sorted[index]) {
        counted[0] = 4;
        for (unsigned i = 4, y = sorted[index]; i; i--, y /= 10)
            counted[i] = (uint16_t)('0' + y % 10);
    } else {
        counted[0] = 1;
        counted[1] = sorted_by_year ? '#' : sorted[index];
    }
    return 1;
}

static uint32_t album_key(const void *record)
{
    return RV_FIELD(record, 0xf0, uint32_t);
}
static const struct library_sorting_service sorting_service = {jump_label};
static const struct album_artists_service artists_service = {.album_key = album_key};
static int has_artists;

const void *(rv_extension_service)(const char *id)
{
    if (!strcmp(id, LIBRARY_SORTING_ID))
        return has_sorting ? &sorting_service : NULL;
    assert(!strcmp(id, ALBUM_ARTISTS_ID));
    return has_artists ? &artists_service : NULL;
}

static void put(void *at, void *value)
{
    memcpy(at, &value, sizeof value);
}

static void start(void)
{
    memset(rows, 0, sizeof rows);
    memset(records, 0, sizeof records);
    memset(jumps, 0, sizeof jumps);
    memset(sorted, 0, sizeof sorted);
    memset(texts, 0, sizeof texts);
    sorted_by_year = has_sorting = has_artists = 0;
    tracks = 0;
    put((uint8_t *)owner + MediaBrowser_track_data, owner);
    put((uint8_t *)browser_words + MediaBrowser_list, list_words);
    put((uint8_t *)browser_words + MediaBrowser_albums, rows);
    put((uint8_t *)list_words + MediaList_root, root_words);
    for (int i = 0; i < 2; i++) {
        unsigned mode = i ? MediaOrderMode_Artist : MediaOrderMode_Album;
        put((uint8_t *)list_words + MediaList_order_index + sizeof(void *) * mode,
            order_words[i]);
        put((uint8_t *)list_words + MediaList_jump_index + sizeof(void *) * mode,
            jumps[i]);
    }
    for (int i = 0; i < MOST; i++)
        put((uint8_t *)entries[i] + MediaEntry_song_record, records[i]);
    memset(&now, 0, sizeof now);
}

static void track(uint32_t album, uint32_t artist, int compilation)
{
    uint8_t *record = records[tracks];
    memcpy(record + MediaRecord_album, &album, 4);
    memcpy(record + MediaRecord_artist, &artist, 4);
    record[MediaRecord_flags_15] = compilation ? MediaRecordFlags15_Compilation : 0;
    order_of_tracks[0][tracks] = order_of_tracks[1][tracks] = (int)tracks;
    tracks++;
}

static void part(int artist, uint32_t letter, uint32_t from)
{
    uint32_t *jump = jumps[artist];
    jump[1 + 2 * jump[0]] = letter;
    jump[2 + 2 * jump[0]] = from;
    jump[0]++;
}

static uint32_t open_rows(uint32_t count)
{
    put((uint8_t *)browser_words + MediaBrowser_albums_end, rows + count);
    memcpy((uint8_t *)root_words + MediaEntry_groups, &tracks, 4);
    for (int i = 0; i < 2; i++)
        memcpy((uint8_t *)order_words[i] + MediaOrder_count, &tracks, 4);
    return labels_open(browser_words);
}

static void check(const char *expected)
{
    uint32_t count = (uint32_t)strlen(expected);
    assert(open_rows(count) == count);
    for (uint32_t i = 0; i < count; i++)
        assert(label_of(i) == (uint32_t)expected[i]);
}

/* The computer sorts The Beatles (artist 2) under B. */
static void stored_letters(void)
{
    start();
    texts[1] = "Abba";
    texts[2] = "The Beatles";
    texts[3] = "Cure";
    texts[21] = "Mix";
    track(10, 1, 0);
    track(10, 1, 0);
    track(20, 3, 1); /* in no row of an artist */
    track(11, 2, 0);
    track(12, 2, 0);
    track(12, 2, 0);
    track(13, 3, 0);
    track(21, 1, 1);
    part(1, 'A', 0);
    part(1, 'B', 3);
    part(1, 'C', 6);
    part(0, 'A', 0);
    part(0, 'M', 2);
    part(0, 'N', 7);
    rows[0] = (struct album){10, 1, 0, 0, 2, 0};
    rows[1] = (struct album){11, 2, 0, 0, 1, 0};
    rows[2] = (struct album){12, 2, 0, 0, 2, 0};
    rows[3] = (struct album){13, 3, 0, 0, 1, 0};
    rows[4] = (struct album){20, 3, 0, 0, 1, AlbumGroupFlags_Compilation};
    rows[5] = (struct album){21, 1, 0, 0, 1, AlbumGroupFlags_Compilation};
    rows[6] = (struct album){9, 9, 0, 0, 1, AlbumGroupFlags_PlaceholderAlbum};
    walked = 0;
    check("ABBCMN!");
    int once = walked;
    check("ABBCMN!");
    assert(walked == once); /* the same rows are not looked at again */

    /* Rows in another order than the stored one, as from an older Library Sorting. */
    struct album moved = rows[0];
    rows[0] = rows[3];
    rows[3] = moved;
    check("!!!!!!!");
    rows[3] = rows[0];
    rows[0] = moved;
    check("ABBCMN!");

    /* Without a stored order the names decide. */
    now.browser = NULL;
    jumps[1][0] = 0;
    check("ATTC!M!");
}

/* Album Artists gives a row the album artist. The row stays where its first track is. */
static void album_artists(void)
{
    start();
    has_artists = 1;
    uint32_t key = 7;
    track(10, 1, 0);
    track(11, 2, 0);
    track(10, 3, 0); /* of the first row */
    track(12, 3, 0);
    memcpy(records[0] + 0xf0, &key, 4);
    memcpy(records[2] + 0xf0, &key, 4);
    part(1, 'A', 0);
    part(1, 'B', 1);
    part(1, 'C', 2);
    rows[0] = (struct album){10, 7, 0, 0, 2, 0};
    rows[1] = (struct album){11, 2, 0, 0, 1, 0};
    rows[2] = (struct album){12, 3, 0, 0, 1, 0};
    check("ABC");
}

static void sort_rows(const char *letters)
{
    start();
    has_sorting = 1;
    uint32_t count = (uint32_t)strlen(letters);
    for (uint32_t i = 0; i < count; i++) {
        rows[i].token = i + 1;
        sorted[i] = letters[i] == '~' ? 0x5b87 : (uint8_t)letters[i];
    }
    walked = 0;
    assert(open_rows(count) == count && !walked);
}

static void steps(void)
{
    sort_rows("AAABCCCC");
    assert(labels_step(0, 1) == 3 && labels_step(3, 1) == 4);
    assert(labels_step(5, 1) == 7 && labels_step(7, 1) == 7);   /* the last row */
    assert(labels_step(6, -1) == 4 && labels_step(4, -1) == 3); /* the start first */
    assert(labels_step(3, -1) == 0 && labels_step(0, -1) == 0);
    sort_rows("AAAA");
    assert(labels_step(1, 1) == 3 && labels_step(2, -1) == 0);
    sort_rows("A");
    assert(labels_step(0, 1) == 0 && labels_step(0, -1) == 0);
    sort_rows("AAB~~~C"); /* a script without letters */
    assert(labels_step(2, 1) == 3 && labels_step(6, -1) == 5);

    /* The compilations start the letters again. */
    sort_rows("SSSTTTUVWXYZABCDEFGHIJKLMNOPQRSSSS");
    assert(labels_step(0, 1) == 3 && labels_step(1, 1) == 3 && labels_step(2, 1) == 3);
    assert(labels_step(33, -1) == 30 && labels_step(30, -1) == 29);

    /* A long group takes more than one step. */
    char long_group[MOST];
    memset(long_group, 'A', MOST - 1);
    long_group[MOST - 1] = 0;
    long_group[1] = 'B';
    sort_rows(long_group);
    assert(labels_step(2, 1) == 2 + MOST_ROWS &&
           labels_step(2 + MOST_ROWS, 1) == MOST - 2);
    assert(labels_step(MOST - 2, -1) == MOST - 2 - MOST_ROWS);
    assert(labels_step(2 + MOST_ROWS, -1) == 2);

    /* Against a plain search. */
    char letters[MOST];
    for (int round = 0; round < 40; round++) {
        int n = 0;
        for (int c = 'A'; c <= 'Z' && n < MOST - 1; c++)
            for (int k = rand() % (round % 2 ? 90 : 4) + 1; k && n < MOST - 1; k--)
                letters[n++] = (char)c;
        letters[n] = 0;
        sort_rows(letters);
        for (int i = 0; i < n; i++) {
            int next = i, back = i;
            while (next < n && letters[next] == letters[i])
                next++;
            if (back && letters[back - 1] != letters[i])
                back--;
            while (back && letters[back - 1] == letters[back])
                back--;
            assert(next - i < MOST_ROWS && i - back < MOST_ROWS);
            assert(labels_step((uint32_t)i, 1) == (uint32_t)(next < n ? next : n - 1));
            assert(labels_step((uint32_t)i, -1) == (uint32_t)back);
        }
    }
}

static void years(void)
{
    start();
    has_sorting = sorted_by_year = 1;
    const uint16_t of[] = {1969, 1969, 1970, 2024, 0, 0};
    memcpy(sorted, of, sizeof of);
    open_rows(6);
    assert(label_of(0) == LABEL_YEAR + 1969 && label_of(3) == LABEL_YEAR + 2024);
    assert(label_of(5) == LABEL_DIGITS);
    assert(labels_step(0, 1) == 2 && labels_step(2, 1) == 3 && labels_step(3, 1) == 4);
    assert(labels_step(5, -1) == 4 && labels_step(4, -1) == 3);
}

int main(void)
{
    stored_letters();
    album_artists();
    steps();
    years();
    return 0;
}
