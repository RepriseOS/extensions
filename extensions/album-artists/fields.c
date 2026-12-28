/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's importer discards the Album Artist (mhod 22), Sort Artist (23) and
 * Sort Album Artist (29) strings. These hooks intern them in the TrackData's
 * artist cache instead and keep one row per song that needs one: a song whose
 * Album Artist is its Artist and that carries no Sort As stores nothing,
 * because the browser resolves a missing Album Artist to the Artist. While the
 * import runs the rows collect in fixed chunks. When it ends each distinct
 * token triple is kept once and a song takes 10 bytes, its persistent id and the
 * number of its triple, sorted by id; dense ids take a number per possible id.
 *
 * The mhods of one mhit are parsed before the next mhit begins, so one
 * pending record collects a song's values and is flushed when another record
 * arrives and when the dataset parse returns; by then the record's own Artist
 * token is final. No token is ever released: a string the cache already holds
 * comes back as the same token without a further reference, so one release by
 * anyone frees it for every record that names it. The strings live as long as
 * the TrackData, whose destruction drops them all.
 *
 * Based on the core's payload/album_artist.c (bfedd72) by lgreitis. */

#include "fields.h"
#include "browser.h"
#include "shared.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include <stdint.h>

enum { TOKEN, SORT_ALBUM_ARTIST, SORT_ARTIST, TOKENS };

#define CHUNK_ROWS 256

struct id {
    uint32_t low, high;
};

struct row {
    struct id id;
    uint32_t tokens[TOKENS];
};

/* The rows of an import in progress, newest chunk first. */
struct chunk {
    struct chunk *next;
    uint32_t count;
    struct row rows[CHUNK_ROWS];
};

static struct {
    void *owner; /* the TrackData of the import, NULL before the first */
    void *cache; /* its artist string cache */
    struct chunk *chunks;
    uint32_t (*triples)[TOKENS]; /* the distinct token triples */
    struct id *ids;              /* sorted, NULL for dense ids */
    uint16_t *numbers;           /* triple + 1 per id, 0 for none */
    uint32_t id_high, first_id, span;
    uint32_t count;
    uint8_t sealed; /* a later mhod only skips its bytes */

    struct {
        const void *record;
        uint32_t tokens[TOKENS];
    } pending;
} table;

static void release(void *block)
{
    if (block)
        rv_free(self, block);
}

static void drop_chunks(void)
{
    while (table.chunks) {
        struct chunk *next = table.chunks->next;
        rv_free(self, table.chunks);
        table.chunks = next;
    }
}

static void clear(void)
{
    if (table.owner)
        browser_invalidate(table.owner);
    drop_chunks();
    release(table.triples);
    release(table.ids ? (void *)table.ids : table.numbers);
    table.triples = NULL;
    table.ids = NULL;
    table.numbers = NULL;
    table.count = 0;
    table.sealed = 0;
    table.pending.record = NULL;
    for (unsigned i = 0; i < TOKENS; i++)
        table.pending.tokens[i] = 0;
}

static const uint32_t *persistent_id(const void *record)
{
    return &RV_FIELD(record, MediaRecord_dbid, const uint32_t);
}

static int before(const struct id *a, const struct id *b)
{
    return a->high < b->high || (a->high == b->high && a->low < b->low);
}

static void append(const void *record, const uint32_t *tokens)
{
    struct chunk *chunk = table.chunks;
    if (!chunk || chunk->count == CHUNK_ROWS) {
        chunk = rv_alloc(self, sizeof *chunk);
        if (!chunk)
            return;
        chunk->next = table.chunks;
        table.chunks = chunk;
    }
    struct row *row = &chunk->rows[chunk->count++];
    table.count++;
    const uint32_t *id = persistent_id(record);
    row->id = (struct id){id[0], id[1]};
    for (unsigned i = 0; i < TOKENS; i++)
        row->tokens[i] = tokens[i];
}

static void flush(void)
{
    const void *record = table.pending.record;
    uint32_t *tokens = table.pending.tokens;
    if (!record)
        return;
    table.pending.record = NULL;
    /* Nothing to keep when the Album Artist is the Artist or empty and no
     * Sort As came with it. */
    uint32_t token = tokens[TOKEN];
    int same = (!token || token == RV_FIELD(record, MediaRecord_artist, uint32_t)) &&
               !tokens[SORT_ALBUM_ARTIST] && !tokens[SORT_ARTIST];
    if (!same)
        append(record, tokens);
    for (unsigned i = 0; i < TOKENS; i++)
        tokens[i] = 0;
}

/* Moves the first `used` triples into a block for `capacity`. Without memory they stay
 * where they are. */
static int size_triples(uint32_t used, uint32_t capacity)
{
    uint32_t (*triples)[TOKENS] = rv_alloc(self, capacity * sizeof *triples);
    if (!triples)
        return 0;
    for (uint32_t i = 0; i < used; i++)
        for (unsigned j = 0; j < TOKENS; j++)
            triples[i][j] = table.triples[i][j];
    release(table.triples);
    table.triples = triples;
    return 1;
}

/* Puts the number of each row's token triple, from 1, in place of its first token and
 * keeps the triples once each. A song past UINT16_MAX triples gets 0, as one without
 * tags. 0 without memory. */
static int number_triples(void)
{
    uint32_t slots = 64, used = 0, capacity = 0;
    while (slots < table.count || (slots - table.count + 1) * 3 <= table.count)
        slots *= 2;
    uint16_t *index = rv_alloc(self, slots * sizeof *index);
    if (!index)
        return 0;
    for (struct chunk *chunk = table.chunks; chunk; chunk = chunk->next) {
        for (uint32_t i = 0; i < chunk->count; i++) {
            uint32_t *tokens = chunk->rows[i].tokens;
            uint32_t slot = tokens[TOKEN] * 0x9e3779b1u ^
                            tokens[SORT_ALBUM_ARTIST] * 0x85ebca6bu ^
                            tokens[SORT_ARTIST] * 0xc2b2ae35u;
            slot = (slot ^ slot >> 16) & (slots - 1);
            for (; index[slot]; slot = (slot + 1) & (slots - 1)) {
                const uint32_t *known = table.triples[index[slot] - 1];
                if (known[0] == tokens[0] && known[1] == tokens[1] &&
                    known[2] == tokens[2])
                    break;
            }
            if (!index[slot] && used < UINT16_MAX) {
                if (used == capacity) {
                    capacity = capacity ? capacity * 2 : 64;
                    if (!size_triples(used, capacity)) {
                        rv_free(self, index);
                        return 0;
                    }
                }
                for (unsigned j = 0; j < TOKENS; j++)
                    table.triples[used][j] = tokens[j];
                index[slot] = (uint16_t)++used;
            }
            tokens[0] = index[slot];
        }
    }
    rv_free(self, index);
    size_triples(used, used); /* gives back what no triple uses */
    return 1;
}

/* One number per possible id, when the ids are close enough together for that to take
 * no more than the sorted ids. Duplicate ids go to the sorted ids. */
static int pack_dense(void)
{
    uint32_t high = table.chunks->rows[0].id.high;
    uint32_t first = UINT32_MAX, last = 0;
    for (struct chunk *chunk = table.chunks; chunk; chunk = chunk->next) {
        for (uint32_t i = 0; i < chunk->count; i++) {
            const struct id *id = &chunk->rows[i].id;
            if (id->high != high)
                return 0;
            if (id->low < first)
                first = id->low;
            if (id->low > last)
                last = id->low;
        }
    }
    uint32_t difference = last - first;
    if (difference >= table.count * ((sizeof(struct id) + sizeof *table.numbers) /
                                     sizeof *table.numbers))
        return 0;
    uint16_t *numbers = rv_alloc(self, (difference + 1) * sizeof *numbers);
    if (!numbers)
        return 0;
    for (struct chunk *chunk = table.chunks; chunk; chunk = chunk->next) {
        for (uint32_t i = 0; i < chunk->count; i++) {
            const struct row *row = &chunk->rows[i];
            uint16_t *number = &numbers[row->id.low - first];
            if (*number) {
                rv_free(self, numbers);
                return 0;
            }
            *number = (uint16_t)row->tokens[0];
        }
    }
    table.numbers = numbers;
    table.first_id = first;
    table.id_high = high;
    table.span = difference + 1;
    return 1;
}

static void swap(uint32_t a, uint32_t b)
{
    struct id id = table.ids[a];
    uint16_t number = table.numbers[a];
    table.ids[a] = table.ids[b];
    table.numbers[a] = table.numbers[b];
    table.ids[b] = id;
    table.numbers[b] = number;
}

static void sift(uint32_t root, uint32_t count)
{
    while (root < count / 2) {
        uint32_t child = root * 2 + 1;
        if (child + 1 < count && before(&table.ids[child], &table.ids[child + 1]))
            child++;
        if (!before(&table.ids[root], &table.ids[child]))
            break;
        swap(root, child);
        root = child;
    }
}

/* The ids and their numbers in one block, each chunk freed as it is copied, heapsorted
 * by id in place. */
static int pack_sorted(void)
{
    uint32_t count = table.count, at = 0;
    table.ids = rv_alloc(self, count * (sizeof *table.ids + sizeof *table.numbers));
    if (!table.ids)
        return 0;
    table.numbers = (uint16_t *)(table.ids + count);
    while (table.chunks) {
        struct chunk *chunk = table.chunks;
        for (uint32_t i = 0; i < chunk->count; i++, at++) {
            table.ids[at] = chunk->rows[i].id;
            table.numbers[at] = (uint16_t)chunk->rows[i].tokens[0];
        }
        table.chunks = chunk->next;
        rv_free(self, chunk);
    }
    for (uint32_t i = count / 2; i; i--)
        sift(i - 1, count);
    for (uint32_t i = count; i > 1; i--) {
        swap(0, i - 1);
        sift(0, i - 1);
    }
    return 1;
}

/* Without memory for the table the import's rows are dropped. */
static void finish(void)
{
    if (table.count && !(number_triples() && (pack_dense() || pack_sorted())))
        clear();
    drop_chunks();
    table.sealed = 1;
}

void fields_import_begin(void *reader)
{
    clear();
    table.owner = RV_FIELD(reader, ITunesReader_owner, void *);
    /* A new library may lie where one lay that loaded before this extension ran. */
    browser_invalidate(table.owner);
    table.cache = (uint8_t *)table.owner + TrackData_artist_cache;
}

void fields_import_end(int status)
{
    flush();
    if (status)
        clear();
    else
        finish();
}

int fields_import_mhod(void *reader, uint32_t body_bytes, void *record,
                       uint32_t mhod_type)
{
    /* Apple's skip treats a negative length as a seek back. */
    if (body_bytes > INT32_MAX)
        return -0xd0;
    if (!table.owner || table.sealed || body_bytes < 16)
        return ITunesDB_SkipImportBytes(reader, (int32_t)body_bytes);
    void *file = RV_FIELD(reader, ITunesReader_file, void *);
    uint64_t start, end;
    if (BufferedFile_GetPosition(file, &start))
        return ITunesDB_SkipImportBytes(reader, (int32_t)body_bytes);
    /* Apple's own arguments for an artist string: UTF-16 in the file, the
     * artist cache's glyph collection. */
    uint32_t token = 0;
    int status =
        ITunesDB_ImportCachedString(reader, 1, mhod_type, table.cache, &token, 1, 1);
    int cursor = BufferedFile_GetPosition(file, &end);
    if (cursor || end < start || end - start > body_bytes)
        return cursor ? cursor : -0xd0;
    /* The padding the decode left, also after a failed optional field. */
    int trailing = ITunesDB_SkipImportBytes(
        reader, (int32_t)(body_bytes - (uint32_t)(end - start)));
    if (trailing)
        return trailing;
    if (status)
        token = 0;
    if (table.pending.record != record)
        flush();
    table.pending.record = record;
    unsigned which = mhod_type == MHOD_SORT_ALBUM_ARTIST ? SORT_ALBUM_ARTIST
                     : mhod_type == MHOD_SORT_ARTIST     ? SORT_ARTIST
                                                         : TOKEN;
    table.pending.tokens[which] = token;
    return 0;
}

void fields_destroy(void *track_data)
{
    if (track_data == table.owner) {
        clear();
        table.owner = table.cache = NULL;
    }
}

int fields_imported(void)
{
    return table.owner != NULL;
}

static const uint32_t *lookup(const void *record)
{
    if (!record || !table.sealed || !table.count ||
        *(void *const *)record != table.owner)
        return NULL;
    const uint32_t *words = persistent_id(record);
    const struct id id = {words[0], words[1]};
    uint32_t at = id.low - table.first_id;
    if (!table.ids) {
        if (id.high != table.id_high || at >= table.span)
            return NULL;
    } else {
        uint32_t high = table.count;
        at = 0;
        while (at < high) {
            uint32_t middle = at + (high - at) / 2;
            if (before(&table.ids[middle], &id))
                at = middle + 1;
            else
                high = middle;
        }
        if (at == table.count || table.ids[at].high != id.high ||
            table.ids[at].low != id.low)
            return NULL;
    }
    return table.numbers[at] ? table.triples[table.numbers[at] - 1] : NULL;
}

uint32_t fields_token(const void *record)
{
    const uint32_t *tokens = lookup(record);
    return tokens ? tokens[TOKEN] : 0;
}

uint32_t fields_sort_token(const void *record, int album_artist)
{
    const uint32_t *tokens = lookup(record);
    return tokens ? tokens[album_artist ? SORT_ALBUM_ARTIST : SORT_ARTIST] : 0;
}

uint32_t fields_read(const void *record, uint16_t *text, uint32_t max_units)
{
    uint32_t token = fields_token(record);
    if (!token || token == RV_FIELD(record, MediaRecord_artist, uint32_t) ||
        !max_units || max_units > INT32_MAX / 2)
        return 0;
    uint32_t bytes = 0;
    if (StringCache_ReadToken(table.cache, token, text, &bytes, max_units * 2))
        return 0;
    uint32_t units = bytes / 2;
    if (units && text[units - 1] >= 0xd800 && text[units - 1] <= 0xdbff)
        units--;
    return units;
}

uint32_t fields_count(void)
{
    return table.count;
}
