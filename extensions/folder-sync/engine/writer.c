// SPDX-License-Identifier: GPL-3.0-only
#include "writer.h"
#include "row.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { ITEM_BYTES = 120, SORT_HEAD = 72, LETTER_HEAD = 40, LIST_HEAD = 108, NO_SLOT = UINT32_MAX };

enum text_kind { TEXT_TITLE = 1, TEXT_PATH = 2, TEXT_ALBUM = 3, TEXT_ARTIST = 4, TEXT_GENRE = 5 };

enum {
    TEXT_COMPOSER = 12,
    TEXT_SHOW = 19,
    TEXT_ALBUM_ARTIST = 22,
    SORTED = 52,
    LETTERS = 53,
    POSITION = 100
};

enum { ALBUM_NAME = 200, ALBUM_BY = 201 };

/* ---- Reading ---- */

enum result library_open(struct cursor *c, struct library *l)
{
    memset(l, 0, sizeof *l);
    if (!c->file.size) {
        return COMPLETE;
    }
    struct record root, part;
    c->error = INVALID;
    const unsigned char *p = record_open(c, 0, c->file.size, "mhbd", 104, &root);
    if (!p || root.end != c->file.size || word(p + 20) > SECTIONS_MOST || root.body > HEAD_BYTES) {
        return c->error;
    }
    l->header = root.body;
    l->count = word(p + 20);
    uint32_t at = root.body;
    for (uint32_t i = 0; i < l->count; i++) {
        if (!record_open(c, at, root.end, "mhsd", 16, &part)) {
            return c->error;
        }
        l->sections[i] = (struct section){part.kind, at, part.end};
        if (part.kind == SECTION_SONGS || part.kind == SECTION_ALBUMS) {
            p = record_view(c, part.body, 12, part.end);
            if (!p || memcmp(p, part.kind == SECTION_SONGS ? "mhlt" : "mhla", 4)) {
                return c->error;
            }
            *(part.kind == SECTION_SONGS ? &l->songs : &l->albums) += word(p + 8);
        }
        at = part.end;
    }
    return at == root.end ? COMPLETE : INVALID;
}

static const struct section *section(const struct library *l, uint32_t kind)
{
    for (uint32_t i = 0; i < l->count; i++) {
        if (l->sections[i].kind == kind) {
            return &l->sections[i];
        }
    }
    return NULL;
}

/* The list record inside a section: where its rows start and how many. */
static int rows(struct writer *w, const struct section *s, const char *tag, uint32_t *at, uint32_t *count)
{
    struct record part;
    const unsigned char *p = record_open(w->old, s->at, s->end, "mhsd", 16, &part);
    p = p ? record_view(w->old, part.body, 12, s->end) : NULL;
    if (!p || memcmp(p, tag, 4) || word(p + 4) < 12 || word(p + 4) > s->end - part.body) {
        w->failed = 1;
        return 0;
    }
    *at = part.body + word(p + 4);
    *count = word(p + 8);
    return 1;
}

/* ---- Writing ---- */

static void flush(struct writer *w)
{
    if (!w->held || w->failed) {
        return;
    }
    if (!w->written) {
        memcpy(w->first, w->buffer, w->held < FIRST_BYTES ? w->held : FIRST_BYTES);
    }
    w->sum = record_sum(w->sum, w->buffer, w->held);
    w->failed = w->out.write(w->out.handle, w->written, w->buffer, w->held);
    w->written += w->held;
    w->held = 0;
}

static void put(struct writer *w, const void *data, uint32_t n)
{
    const unsigned char *p = data;
    if (n > UINT32_MAX - w->written - w->held) {
        w->failed = 1;
    }
    while (n && !w->failed) {
        uint32_t part = w->room - w->held;
        part = part < n ? part : n;
        memcpy(w->buffer + w->held, p, part);
        w->held += part;
        p += part;
        n -= part;
        if (w->held == w->room) {
            flush(w);
        }
    }
}

static uint32_t place(const struct writer *w)
{
    return w->written + w->held;
}

/* Sets a word that was written as zero. The sum of the bytes on disk already
 * includes them as zeros. Adler-32 is linear, so their share is added at the
 * end. */
static void patch(struct writer *w, uint32_t at, uint32_t value)
{
    unsigned char b[4];
    put_word(b, value);
    uint32_t n = 0;
    for (; n < 4 && at + n < w->written; n++) {
        w->patch_sum = (w->patch_sum + b[n]) % 65521;
        w->patch_weight = (uint32_t)((w->patch_weight + (uint64_t)b[n] * ((at + n) % 65521)) % 65521);
    }
    for (uint32_t i = 0; i < n && at + i < FIRST_BYTES; i++) {
        w->first[at + i] = b[i];
    }
    if (n && at + n > FIRST_BYTES && !w->failed) {
        w->failed = w->out.write(w->out.handle, at, b, n);
    }
    for (; n < 4; n++) {
        w->buffer[at + n - w->written] = b[n];
    }
}

uint32_t writer_sum(const struct writer *w)
{
    uint32_t a = (w->sum & 65535) + w->patch_sum, size = w->written % 65521;
    uint32_t share = (uint32_t)(((uint64_t)size * w->patch_sum + 65521 - w->patch_weight) % 65521);
    return a % 65521 | ((w->sum >> 16) + share) % 65521 << 16;
}

static void copy(struct writer *w, uint32_t at, uint32_t end)
{
    while (at < end && !w->failed) {
        /* What the window has is taken first. */
        uint32_t base = w->old->base, have = w->old->available, n = end - at < 4096 ? end - at : 4096;
        if (at >= base && at - base < have) {
            n = end - at < have - (at - base) ? end - at : have - (at - base);
        }
        const unsigned char *p = record_view(w->old, at, n, end);
        if (!p) {
            w->failed = 1;
            return;
        }
        put(w, p, n);
        at += n;
    }
}

/* A record whose size comes later. */
static uint32_t open_part(struct writer *w, const char *tag, uint32_t header, uint32_t kind)
{
    static const unsigned char zeros[96];
    unsigned char b[16] = {0};
    uint32_t at = place(w);
    memcpy(b, tag, 4);
    put_word(b + 4, header);
    put_word(b + 12, kind);
    put(w, b, 16);
    put(w, zeros, header - 16);
    return at;
}

static uint32_t open_rows(struct writer *w, const char *tag)
{
    static const unsigned char zeros[80];
    unsigned char b[12] = {0};
    uint32_t at = place(w);
    memcpy(b, tag, 4);
    put_word(b + 4, 92);
    put(w, b, 12);
    put(w, zeros, 80);
    return at;
}

static void put_text(struct writer *w, uint32_t kind, const char *text)
{
    unsigned char b[HEAD_BYTES];
    put(w, b, text_record(b, sizeof b, kind, text));
}

/* ---- Albums ---- */

static uint64_t stir(uint64_t h)
{
    h = (h ^ h >> 33) * 0xff51afd7ed558ccdu;
    h = (h ^ h >> 33) * 0xc4ceb9fe1a85ec53u;
    return h ^ h >> 33;
}

static uint64_t text_hash(const unsigned char *p, uint32_t n)
{
    uint64_t h = 14695981039346656037u;
    while (n--) {
        h = (h ^ *p++) * 1099511628211u;
    }
    return stir(h);
}

/* Two albums are one when their names and their artists are the same. */
static uint64_t album_key(uint64_t name, uint64_t by)
{
    return stir(name * 3 + by);
}

static uint32_t slot_of(uint64_t v)
{
    v *= 0x9e3779b97f4a7c15u;
    return (uint32_t)(v >> 32);
}

/* A slot holds an album twice its number plus one, plus two for an entry by
 * its ID. */
static struct album *find_album(struct writer *w, uint64_t key, uint32_t by_id, uint32_t *empty)
{
    uint32_t at = slot_of(key + by_id) & w->slots_mask;
    for (; w->slots[at]; at = (at + 1) & w->slots_mask) {
        struct album *a = &w->albums[(w->slots[at] - 1) / 2];
        if ((w->slots[at] - 1) % 2 == by_id && (by_id ? a->id == key : a->text == key)) {
            return a;
        }
    }
    if (empty) {
        *empty = at;
    }
    return NULL;
}

static struct album *new_album(struct writer *w, uint64_t text, uint32_t id, uint32_t slot)
{
    uint32_t n = w->albums_count++;
    w->albums[n] = (struct album){.text = text, .id = id};
    w->slots[slot] = n * 2 + 1;
    return &w->albums[n];
}

/* The text of a record in UTF-16, cut to what fits. */
static const unsigned char *text(struct writer *w, const struct record *field, uint32_t most, uint32_t *bytes)
{
    const unsigned char *p = record_view(w->old, field->body, 16, field->end);
    if (!p || word(p) != 1) {
        *bytes = 0;
        return p ? p : NULL;
    }
    uint32_t n = word(p + 4), room = field->end - field->body - 16;
    n = (n < room ? n : room) & ~1u;
    *bytes = n < most ? n : most;
    return record_view(w->old, field->body + 16, *bytes, field->end);
}

static int read_albums(struct writer *w)
{
    const struct section *s = section(w->library, SECTION_ALBUMS);
    uint32_t at, count;
    if (!s) {
        return 1;
    }
    if (!rows(w, s, "mhla", &at, &count) || count != w->library->albums) {
        return 0;
    }
    while (count--) {
        struct record row, field;
        const unsigned char *p = record_open(w->old, at, s->end, "mhia", 20, &row);
        if (!p) {
            return 0;
        }
        uint32_t id = word(p + 16), n;
        uint64_t representative = 0;
        if (row.body - at >= 0x28) {
            p = record_view(w->old, at + 0x20, 8, row.body);
            if (!p) {
                return 0;
            }
            representative = word(p) | (uint64_t)word(p + 4) << 32;
        }
        uint64_t parts[2] = {text_hash(NULL, 0), text_hash(NULL, 0)};
        at = row.body;
        for (uint32_t i = 0; i < row.kind; i++, at = field.end) {
            if (!record_open(w->old, at, row.end, "mhod", 24, &field)) {
                return 0;
            }
            if (field.kind == ALBUM_NAME || field.kind == ALBUM_BY) {
                if (!(p = text(w, &field, TEXT_MOST, &n))) {
                    return 0;
                }
                parts[field.kind - ALBUM_NAME] = text_hash(p, n);
            }
        }
        at = row.end;
        uint64_t key = album_key(parts[0], parts[1]);
        uint32_t slot;
        struct album *a = NULL;
        if (!find_album(w, key, 0, &slot)) {
            a = new_album(w, key, id, slot);
        } else {
            a = &w->albums[w->albums_count++];
            *a = (struct album){.text = key, .id = id};
        }
        a->representative = representative;
        if (id && !find_album(w, id, 1, &slot)) {
            w->slots[slot] = (uint32_t)(a - w->albums) * 2 + 2;
        }
        w->next_album = id >= w->next_album && id < UINT32_MAX / 2 ? id + 1 : w->next_album;
    }
    return 1;
}

static uint64_t persistent_id(const struct writer *w, uint32_t position)
{
    const uint32_t *id = &w->names[2 * (position - 1)];
    return id[0] | (uint64_t)id[1] << 32;
}

static void use(struct writer *w, struct album *a, int ours)
{
    uint32_t position = w->order->count;
    uint64_t id = persistent_id(w, position);
    if (!a->first) {
        a->first = position;
        w->albums_used++;
    }
    if (id && (!a->fallback || id < persistent_id(w, a->fallback))) {
        a->fallback = position;
    }
    if (id && id == a->representative) {
        a->chosen = position;
    }
    a->foreign |= !ours;
    w->order->songs[position - 1].album = (uint32_t)(a - w->albums) + 1;
}

static void spill(struct writer *w, const void *data, uint32_t n)
{
    const unsigned char *p = data;
    while (n && !w->failed) {
        if (w->spill_held == sizeof w->spill) {
            w->failed = w->spill_out.write(w->spill_out.handle, w->spilled, w->spill, w->spill_held);
            w->spilled += w->spill_held;
            w->spill_held = 0;
        }
        uint32_t part = sizeof w->spill - w->spill_held;
        part = part < n ? part : n;
        memcpy(w->spill + w->spill_held, p, part);
        w->spill_held += part;
        p += part;
        n -= part;
    }
}

static uint32_t random_word(struct writer *w)
{
    w->random ^= w->random << 13;
    w->random ^= w->random >> 17;
    w->random ^= w->random << 5;
    return w->random;
}

struct taken {
    const unsigned char *at;
    uint32_t bytes;
};

static void spill_album(struct writer *w, uint32_t id, const struct taken *name, const struct taken *by,
                        const unsigned char *song)
{
    unsigned char b[88] = "mhia", t[40] = "mhod";
    uint32_t fields = !!name->bytes + !!by->bytes;
    put_word(b + 4, sizeof b);
    put_word(b + 8, (uint32_t)sizeof b + fields * 40 + name->bytes + by->bytes);
    put_word(b + 12, fields);
    put_word(b + 16, id);
    put_word(b + 20, random_word(w));
    put_word(b + 24, random_word(w));
    put_word(b + 28, 2u | (uint32_t)(song[0x1e] != 0) << 16);
    memcpy(b + 0x20, song + 0x70, 8);
    spill(w, b, sizeof b);
    for (int i = 0; i < 2; i++) {
        const struct taken *v = i ? by : name;
        if (v->bytes) {
            put_word(t + 4, 24);
            put_word(t + 8, 40 + v->bytes);
            put_word(t + 12, i ? ALBUM_BY : ALBUM_NAME);
            put_word(t + 24, 1);
            put_word(t + 28, v->bytes);
            put_word(t + 32, 1);
            spill(w, t, sizeof t);
            spill(w, v->at, v->bytes);
        }
    }
}

/* ---- Songs ---- */

static uint16_t small(uint32_t v)
{
    return v < 65535 ? (uint16_t)v : 65535;
}

struct row_texts {
    struct taken album, artist, album_artist;
};

static const uint8_t order_of[][2] = {
    {TEXT_TITLE, ORDER_TITLE}, {TEXT_ALBUM, ORDER_ALBUM},       {TEXT_ARTIST, ORDER_ARTIST},
    {TEXT_GENRE, ORDER_GENRE}, {TEXT_COMPOSER, ORDER_COMPOSER}, {TEXT_SHOW, ORDER_SHOW},
};

static void take_text(struct writer *w, struct order_song *song, uint32_t kind, const unsigned char *p,
                      uint32_t n)
{
    for (unsigned i = 0; i < sizeof order_of / sizeof *order_of; i++) {
        if (order_of[i][0] == kind) {
            order_text(w->order, song, (enum order_text)order_of[i][1], p, n);
        }
    }
    if (kind == TEXT_ALBUM_ARTIST) {
        order_text(w->order, song, ORDER_ALBUM_ARTIST, p, n);
    }
}

static struct order_song *new_song(struct writer *w, const unsigned char *head, uint32_t size)
{
    struct order_song *song = order_add(w->order);
    if (!song) {
        w->failed = 1;
        return NULL;
    }
    song->album = 0; /* no album row resolved yet */
    song->compilation = head[0x1e] != 0;
    song->track = small(word(head + 0x2c));
    song->disc = size >= 0x60 ? small(word(head + 0x5c)) : 0;
    song->season = size >= 0xdc ? small(word(head + 0xd4)) : 0;
    song->episode = size >= 0xdc ? small(word(head + 0xd8)) : 0;
    uint32_t i = w->order->count - 1;
    w->ids[i] = word(head + 16);
    w->names[2 * i] = size >= 0x78 ? word(head + 0x70) : 0;
    w->names[2 * i + 1] = size >= 0x78 ? word(head + 0x74) : 0;
    if (i && w->ids[i] <= w->ids[i - 1]) {
        w->sorted = 0;
    }
    return song;
}

static uint32_t album_id(struct writer *w, const struct row_texts *t, const unsigned char *song)
{
    const struct taken *by = t->album_artist.bytes ? &t->album_artist : &t->artist;
    uint64_t key = album_key(text_hash(t->album.at, t->album.bytes), text_hash(by->at, by->bytes));
    uint32_t slot;
    uint32_t previous = word(song + 0x120);
    struct album *a = previous ? find_album(w, previous, 1, NULL) : NULL;
    if (!a || a->text != key) {
        a = find_album(w, key, 0, &slot);
    }
    if (!a) {
        if (w->albums_count == w->albums_most) {
            w->failed = w->full = 1;
            return 0;
        }
        a = new_album(w, key, w->next_album++, slot);
        a->representative = persistent_id(w, w->order->count);
        spill_album(w, a->id, &t->album, by, song);
    }
    use(w, a, 1);
    return a->id;
}

void row_plays(unsigned char *head, uint32_t size, const struct plays *p)
{
    if (size >= 0x70) {
        put_word(head + 0x50, word(head + 0x50) + p->count);
        put_word(head + 0x54, word(head + 0x54) + p->count);
        if (p->last) {
            put_word(head + 0x58, p->last);
        }
        put_word(head + 0x6c, p->bookmark);
    }
    if (p->rating <= 100) {
        head[31] = (unsigned char)p->rating;
    }
    if (size >= 0xb4 && p->count) {
        head[0xb2] = 1; /* no longer new */
    }
    if (p->skips) {
        if (size >= 0x9c) {
            put_word(head + 0x98, word(head + 0x98) + p->skips);
        }
        if (size >= 0xa0) {
            put_word(head + 0x9c, word(head + 0x9c) + p->skips);
        }
        if (size >= 0xa4) {
            put_word(head + 0xa0, p->last_skip);
        }
    }
}

int writer_keep(struct writer *w, uint32_t at, const struct edit *edit)
{
    struct record row, field;
    const unsigned char *p = record_open(w->old, at, w->old->file.size, "mhit", 0x68, &row);
    uint32_t size = row.body - at, n;
    if (w->failed || !p || !(p = record_view(w->old, at, size < HEAD_BYTES ? size : HEAD_BYTES, row.end))) {
        return w->failed = 1;
    }
    uint32_t held = size < HEAD_BYTES ? size : HEAD_BYTES;
    memcpy(w->head, p, held);
    int ours = held >= 0x268 && word(p + 0x258) == OUR_SONG;
    struct order_song *song = new_song(w, w->head, held);
    if (!song) {
        return 1;
    }
    uint32_t by_artist = 0, path_bytes = 0;
    struct taken words[3] = {{w->words[0], 0}, {w->words[1], 0}, {w->words[2], 0}};
    for (uint32_t i = 0, from = row.body; i < row.kind; i++, from = field.end) {
        if (!record_open(w->old, from, row.end, "mhod", 16, &field)) {
            return w->failed = 1;
        }
        if (field.kind == TEXT_PATH) {
            path_bytes += field.end - from;
        }
        if (field.kind == TEXT_ARTIST || field.kind == TEXT_ALBUM_ARTIST || field.kind == TEXT_TITLE ||
            field.kind == TEXT_ALBUM || field.kind == TEXT_GENRE || field.kind == TEXT_COMPOSER ||
            field.kind == TEXT_SHOW) {
            if (!(p = text(w, &field, TEXT_MOST, &n))) {
                return w->failed = 1;
            }
            take_text(w, song, field.kind, p, n);
            int word_at = field.kind == TEXT_ALBUM ? 0 : field.kind == TEXT_ARTIST ? 1 : 2;
            if (field.kind == TEXT_ALBUM || field.kind == TEXT_ARTIST || field.kind == TEXT_ALBUM_ARTIST) {
                memcpy(w->words[word_at], p, n);
                words[word_at].bytes = n;
            }
            by_artist |= field.kind == TEXT_ALBUM_ARTIST && n;
        }
    }
    if (!by_artist) {
        song->key[ORDER_ALBUM_ARTIST] = song->key[ORDER_ARTIST];
    }
    uint32_t album = held >= 0x124 ? word(w->head + 0x120) : 0;
    struct album *a = album ? find_album(w, album, 1, NULL) : NULL;
    if (a) {
        use(w, a, ours);
    } else if (ours) {
        /* Another program numbered the albums again. */
        put_word(w->head + 0x120, album_id(w, &(struct row_texts){words[0], words[1], words[2]}, w->head));
    }
    if (edit && edit->plays) {
        row_plays(w->head, held, edit->plays);
    }
    if (edit && held >= 0x268 && edit->set_mark) {
        put_word(w->head + 0x258, OUR_SONG);
        put_word(w->head + 0x25c, edit->mark);
    }
    if (edit && held >= 0x268 && edit->set_sound) {
        put_word(w->head + 0x260, edit->sound);
    }
    if (edit && edit->set_art && held >= 0x164) {
        row_cover(w->head, edit->art, edit->art_bytes);
    }
    if (!edit || !edit->path) {
        put(w, w->head, held);
        copy(w, at + held, row.end);
        return w->failed;
    }
    unsigned char path[HEAD_BYTES];
    uint32_t bytes = path_record(path, sizeof path, edit->path);
    if (!bytes || !path_bytes) {
        return w->failed = 1;
    }
    put_word(w->head + 8, row.end - at - path_bytes + bytes);
    put(w, w->head, held);
    copy(w, at + held, row.body);
    for (uint32_t i = 0, from = row.body; i < row.kind && !w->failed; i++, from = field.end) {
        if (!record_open(w->old, from, row.end, "mhod", 16, &field)) {
            return w->failed = 1;
        }
        if (field.kind == TEXT_PATH) {
            put(w, path, bytes);
        } else {
            copy(w, from, field.end);
        }
    }
    return w->failed;
}

int writer_add(struct writer *w, unsigned char *row, uint32_t bytes, uint32_t id)
{
    struct row_texts t = {0};
    uint32_t size = word(row + 4);
    if (w->failed) {
        return 1;
    }
    id = id ? id : w->next_song++;
    put_word(row + 16, id);
    put_word(row + 0x1f4, id + 1);
    put_word(row + 0x124, w->library_id[0]);
    put_word(row + 0x128, w->library_id[1]);
    if (!word(row + 0x70) && !word(row + 0x74)) {
        put_word(row + 0x70, random_word(w));
        put_word(row + 0x74, random_word(w));
    }
    struct order_song *song = new_song(w, row, size);
    if (!song) {
        return 1;
    }
    for (uint32_t at = size; at < bytes; at += word(row + at + 8)) {
        uint32_t kind = word(row + at + 12);
        struct taken v = {row + at + 40, word(row + at + 28)};
        take_text(w, song, kind, v.at, v.bytes);
        if (kind == TEXT_ALBUM) {
            t.album = v;
        } else if (kind == TEXT_ARTIST) {
            t.artist = v;
        } else if (kind == TEXT_ALBUM_ARTIST) {
            t.album_artist = v;
        }
    }
    if (!t.album_artist.bytes) {
        song->key[ORDER_ALBUM_ARTIST] = song->key[ORDER_ARTIST];
    }
    put_word(row + 0x120, album_id(w, &t, row));
    put(w, row, bytes);
    return w->failed;
}

/* ---- Playlists ---- */

/* The song with an ID, or NO_SLOT. lists[1] has the songs by ID when they do
 * not lie that way. */
static uint32_t song_by_id(const struct writer *w, uint32_t id)
{
    const uint32_t *by_id = w->sorted ? NULL : w->order->lists[1];
    uint32_t low = 0, high = w->order->count;
    while (low < high) {
        uint32_t mid = (low + high) / 2, song = by_id ? by_id[mid] : mid;
        if (w->ids[song] == id) {
            return song;
        }
        if (w->ids[song] < id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return NO_SLOT;
}

static void sift(uint32_t *a, const uint32_t *ids, uint32_t at, uint32_t n)
{
    for (uint32_t x = a[at], next; (next = 2 * at + 1) < n; at = next) {
        next += next + 1 < n && ids[a[next]] < ids[a[next + 1]];
        if (ids[a[next]] <= ids[x]) {
            break;
        }
        a[at] = a[next];
        a[next] = x;
    }
}

static void index_ids(struct writer *w)
{
    uint32_t *a = w->order->lists[1], n = w->order->count;
    if (w->sorted) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        a[i] = i;
    }
    for (uint32_t i = n / 2; i--;) {
        sift(a, w->ids, i, n);
    }
    for (uint32_t i = n; i-- > 1;) {
        uint32_t x = a[0];
        a[0] = a[i];
        a[i] = x;
        sift(a, w->ids, 0, i);
    }
}

static void put_item(struct writer *w, uint32_t song, uint32_t item, uint32_t position)
{
    unsigned char b[ITEM_BYTES] = "mhip";
    put_word(b + 4, 76);
    put_word(b + 8, ITEM_BYTES);
    put_word(b + 12, 1);
    put_word(b + 20, item);
    put_word(b + 24, w->ids[song]);
    put_word(b + 28, w->now);
    put_word(b + 44, w->names[2 * song]);
    put_word(b + 48, w->names[2 * song + 1]);
    memcpy(b + 76, "mhod", 4);
    put_word(b + 80, 24);
    put_word(b + 84, 44);
    put_word(b + 88, POSITION);
    put_word(b + 100, position);
    put(w, b, sizeof b);
}

static void put_sorted(struct writer *w)
{
    static const uint8_t kinds[] = {3, 5, 4, 7, 18, 35, 36, 29, 30, 31};
    uint32_t n = w->order->count;
    for (unsigned k = 0; k < sizeof kinds; k++) {
        const uint32_t *list = order_list(w->order, kinds[k]);
        unsigned char b[SORT_HEAD] = "mhod";
        put_word(b + 4, 24);
        put_word(b + 8, SORT_HEAD + 4 * n);
        put_word(b + 12, SORTED);
        put_word(b + 24, kinds[k]);
        put_word(b + 28, n);
        put(w, b, sizeof b);
        for (uint32_t i = 0; i < n && !w->failed; i++) {
            put_word(b, list[i]);
            put(w, b, 4);
        }
        if (!n || order_letter(w->order, kinds[k], list[0]) < 0) {
            continue;
        }
        uint32_t runs = 0;
        int last = -1;
        for (uint32_t i = 0; i < n; i++) {
            int letter = order_letter(w->order, kinds[k], list[i]);
            runs += letter != last;
            last = letter;
        }
        memset(b, 0, sizeof b);
        memcpy(b, "mhod", 4);
        put_word(b + 4, 24);
        put_word(b + 8, LETTER_HEAD + 12 * runs);
        put_word(b + 12, LETTERS);
        put_word(b + 24, kinds[k]);
        put_word(b + 28, runs);
        put(w, b, LETTER_HEAD);
        for (uint32_t i = 0, from = 0; i < n; i = from) {
            int letter = order_letter(w->order, kinds[k], list[i]);
            while (from < n && order_letter(w->order, kinds[k], list[from]) == letter) {
                from++;
            }
            put_word(b, (uint32_t)letter);
            put_word(b + 4, i);
            put_word(b + 8, from - i);
            put(w, b, 12);
        }
    }
}

static uint32_t sorted_records(const struct writer *w)
{
    return w->order->count ? 16 : 10;
}

static void close_list(struct writer *w, uint32_t at, uint32_t items)
{
    patch(w, at + 8, place(w) - at);
    if (items) {
        patch(w, at + 16, items);
    }
}

/* A list header without its size, which close_list sets. It sets the count as
 * well when that is not known yet. */
static void put_list_head(struct writer *w, uint32_t fields, uint32_t items)
{
    put_word(w->head + 8, 0);
    put_word(w->head + 12, fields);
    put_word(w->head + 16, items);
}

static void put_new_head(struct writer *w, uint32_t fields, uint32_t items, uint32_t low, uint32_t high,
                         uint32_t stamp)
{
    unsigned char *b = w->head;
    memset(b, 0, LIST_HEAD);
    memcpy(b, "mhyp", 4);
    put_word(b + 4, LIST_HEAD);
    put_list_head(w, fields, items);
    put_word(b + 0x18, stamp);
    put_word(b + 0x1c, low);
    put_word(b + 0x20, high);
    put_word(b + 0x28, 1);
    put_word(b + 0x2c, 1);
    put_word(b + 0x3c, w->library_id[0]);
    put_word(b + 0x40, w->library_id[1]);
    put_word(b + 0x44, low);
    put_word(b + 0x48, high);
}

static void put_master_items(struct writer *w, uint32_t at)
{
    for (uint32_t i = 0; i < w->order->count && !w->failed; i++) {
        put_item(w, i, w->ids[i], w->ids[i]);
    }
    close_list(w, at, 0);
}

static void new_master(struct writer *w, const uint32_t id[2])
{
    uint32_t at = place(w);
    put_new_head(w, 1 + sorted_records(w), w->order->count, id[0], id[1], w->now);
    w->head[20] = 1;
    put(w, w->head, LIST_HEAD);
    put_text(w, TEXT_TITLE, "iPod");
    put_sorted(w);
    put_master_items(w, at);
}

/* A playlist of the old file. Songs that are gone leave it. */
static void keep_list(struct writer *w, uint32_t at, uint32_t *item)
{
    struct record row, field;
    const unsigned char *p = record_open(w->old, at, w->old->file.size, "mhyp", 48, &row);
    uint32_t size = row.body - at;
    if (!p || size > HEAD_BYTES || !(p = record_view(w->old, at, size, row.end))) {
        w->failed = 1;
        return;
    }
    memcpy(w->head, p, size);
    int master = p[20] == 1, podcasts = p[42] == 1;
    uint32_t items = word(p + 16), fields = row.kind, first = row.body, out = place(w);
    for (uint32_t i = 0; i < row.kind; i++, first = field.end) {
        if (!record_open(w->old, first, row.end, "mhod", 16, &field)) {
            w->failed = 1;
            return;
        }
        fields -= field.kind == SORTED || field.kind == LETTERS;
    }
    put_list_head(w, fields + (master ? sorted_records(w) : 0), master ? w->order->count : 0);
    put(w, w->head, size);
    for (uint32_t i = 0, from = row.body; i < row.kind && !w->failed; i++, from = field.end) {
        if (!record_open(w->old, from, row.end, "mhod", 16, &field)) {
            w->failed = 1;
            return;
        }
        if (field.kind != SORTED && field.kind != LETTERS) {
            copy(w, from, field.end);
        }
    }
    if (master) {
        put_sorted(w);
        put_master_items(w, out);
        return;
    }
    uint32_t kept = 0;
    for (uint32_t from = first; items-- && !w->failed; from = field.end) {
        p = record_open(w->old, from, row.end, "mhip", 28, &field);
        if (!p) {
            w->failed = 1;
            return;
        }
        uint32_t group = word(p + 16), id = word(p + 24), head = field.body - from;
        /* Groups of a podcast list have no song and the songs point to them. */
        if (!group && song_by_id(w, id) == NO_SLOT) {
            continue;
        }
        kept++;
        if (podcasts || head > HEAD_BYTES || !(p = record_view(w->old, from, head, row.end))) {
            copy(w, from, field.end);
            continue;
        }
        memcpy(w->head, p, head);
        put_word(w->head + 20, (*item)++);
        put(w, w->head, head);
        copy(w, field.body, field.end);
    }
    close_list(w, out, kept);
}

static void put_lists(struct writer *w, uint32_t kind, const struct lists *lists, const uint32_t master[2])
{
    const struct section *s = section(w->library, kind);
    s = s ? s : section(w->library, SECTION_LISTS);
    s = s ? s : section(w->library, SECTION_PODCASTS);
    uint32_t start = open_part(w, "mhsd", 96, kind), head = open_rows(w, "mhlp");
    uint32_t first = 0, count = 0, written = 0, item = w->next_song;
    struct record row;
    if (s && !rows(w, s, "mhlp", &first, &count)) {
        return;
    }
    int seen = 0;
    for (uint32_t i = 0, at = first; i < count && !w->failed; i++, at = row.end) {
        const unsigned char *p = record_open(w->old, at, s->end, "mhyp", 48, &row);
        if (!p || (!i && p[20] != 1)) {
            w->failed = 1;
            return;
        }
        if (!list_is_ours(p) || !i) {
            keep_list(w, at, &item);
            seen = 1;
            written++;
        }
        if (!i) {
            index_ids(w);
        }
    }
    if (!seen) {
        new_master(w, master);
        index_ids(w);
        written = 1;
    }
    /* Ours come in their old order mostly, so the search for a kept one goes
     * on where the last one was. */
    struct list list;
    uint32_t at = first, looked = 0;
    int more = 0;
    lists->restart(lists->context);
    while (!w->failed && (more = lists->next(lists->context, &list)) > 0) {
        if (list.name) {
            uint32_t out = place(w), song;
            put_new_head(w, 1, list.items, list.id, OUR_LIST, list.stamp);
            put(w, w->head, LIST_HEAD);
            put_text(w, TEXT_TITLE, list.name);
            for (uint32_t i = 0; i < list.items && !w->failed; i++, item++) {
                if (lists->item(lists->context, &song) || song >= w->order->count) {
                    w->failed = 1;
                    return;
                }
                put_item(w, song, item, item);
            }
            close_list(w, out, 0);
            written++;
            continue;
        }
        for (uint32_t tries = 0; tries < count && !w->failed; tries++) {
            uint32_t here = at;
            const unsigned char *p = record_open(w->old, at, s->end, "mhyp", 48, &row);
            if (!p) {
                w->failed = 1;
                return;
            }
            at = row.end;
            if (++looked == count) {
                looked = 0;
                at = first;
            }
            if (list_is_ours(p) && word(p + 28) == list.id) {
                keep_list(w, here, &item);
                written++;
                break;
            }
        }
    }
    if (more < 0) {
        w->failed = 1;
    }
    patch(w, head + 8, written);
    patch(w, start + 8, place(w) - start);
}

static uint32_t album_representative(const struct album *a)
{
    if (a->chosen) {
        return a->chosen;
    }
    return a->representative && a->fallback ? a->fallback : a->first;
}

static void put_albums(struct writer *w)
{
    const struct section *s = section(w->library, SECTION_ALBUMS);
    uint32_t start = open_part(w, "mhsd", 96, SECTION_ALBUMS), head = open_rows(w, "mhla"), at, count;
    if (s && rows(w, s, "mhla", &at, &count)) {
        struct record row;
        for (uint32_t i = 0; i < count && !w->failed; i++, at = row.end) {
            if (!record_open(w->old, at, s->end, "mhia", 20, &row)) {
                w->failed = 1;
            } else if (w->albums[i].first) {
                const struct album *a = &w->albums[i];
                uint32_t from = at;
                if (!a->foreign && row.body - at >= 0x20) {
                    unsigned char flag[2] = {w->order->songs[album_representative(a) - 1].compilation, 0};
                    copy(w, from, at + 0x1e);
                    put(w, flag, sizeof flag);
                    from = at + 0x20;
                }
                if (a->representative && !a->chosen) {
                    unsigned char id[8];
                    uint64_t replacement = a->fallback ? persistent_id(w, a->fallback) : 0;
                    put_word(id, (uint32_t)replacement);
                    put_word(id + 4, (uint32_t)(replacement >> 32));
                    copy(w, from, at + 0x20);
                    put(w, id, sizeof id);
                    from = at + 0x28;
                }
                copy(w, from, row.end);
            }
        }
    }
    /* Then the new ones, through the buffer they came from. */
    if (w->spilled) {
        w->failed = w->failed || w->spill_out.write(w->spill_out.handle, w->spilled, w->spill, w->spill_held);
        uint32_t end = w->spilled + w->spill_held;
        for (uint32_t from = 0, n; from < end && !w->failed; from += n) {
            n = end - from < sizeof w->spill ? end - from : (uint32_t)sizeof w->spill;
            w->failed = w->spill_in.read(w->spill_in.handle, from, w->spill, n);
            put(w, w->spill, n);
        }
    } else {
        put(w, w->spill, w->spill_held);
    }
    patch(w, head + 8, w->albums_used);
    patch(w, start + 8, place(w) - start);
}

/* ---- The whole file ---- */

static uint32_t slots_for(uint32_t entries)
{
    uint32_t n = 64;
    while (n < entries + entries / 2) {
        n *= 2;
    }
    return n;
}

uint32_t writer_bytes(const struct library *l, uint32_t added, uint32_t new_albums)
{
    uint64_t songs = (uint64_t)l->songs + added, albums = (uint64_t)l->albums + new_albums;
    if (songs > 1000000 || albums > 1000000) {
        return UINT32_MAX;
    }
    return (uint32_t)(albums * sizeof(struct album) + songs * 12 +
                      slots_for((uint32_t)albums + l->albums) * 4) +
           order_bytes((uint32_t)songs);
}

void writer_begin(struct writer *w, const struct writer_setup *s)
{
    memset(w, 0, sizeof *w);
    uint32_t songs = s->library->songs + s->added, albums = s->library->albums + s->new_albums;
    w->old = s->old;
    w->library = s->library;
    w->out = s->out;
    w->spill_out = s->spill_out;
    w->spill_in = s->spill_in;
    w->order = s->order;
    w->next_song = s->next_song ? s->next_song : 1;
    w->next_album = 1;
    w->now = s->now;
    w->most = songs;
    w->albums_most = albums;
    w->random = s->seed ? s->seed : 1;
    w->sum = 1;
    w->buffer = s->buffer;
    w->room = s->buffer_bytes;
    w->sorted = 1;
    unsigned char *at = s->memory, *end = at + s->bytes;
    w->albums = (struct album *)at;
    w->ids = (uint32_t *)(w->albums + albums);
    w->names = w->ids + songs;
    w->slots = w->names + 2 * songs;
    uint32_t slots = slots_for(albums + s->library->albums);
    w->slots_mask = slots - 1;
    at = (unsigned char *)(w->slots + slots);
    memset(w->slots, 0, slots * sizeof *w->slots);
    order_begin(w->order, at, (uint32_t)(end - at), songs);
    if (!read_albums(w)) {
        w->failed = 1;
        return;
    }
    if (s->library->header) {
        const unsigned char *p = record_view(w->old, 0, s->library->header, w->old->file.size);
        if (!p) {
            w->failed = 1;
            return;
        }
        memcpy(w->head, p, s->library->header);
        memset(w->head + 0x58, 0, s->library->header >= 0x6c ? 20 : 0);
        /* The signature of a computer, for the library that it wrote. */
        memset(w->head + 0x72, 0, s->library->header >= 0xa0 ? 46 : 0);
        w->library_id[0] = word(p + 0x24);
        w->library_id[1] = word(p + 0x28);
    } else {
        memcpy(w->head, "mhbd", 4);
        put_word(w->head + 4, 244);
        put_word(w->head + 16, 0x30);
        w->head[0x30] = 1;
        for (uint32_t i = 0; i < 2; i++) {
            w->library_id[i] = random_word(w);
            put_word(w->head + 0x18 + 4 * i, random_word(w));
            put_word(w->head + 0x24 + 4 * i, w->library_id[i]);
            put_word(w->head + 0x48 + 4 * i, random_word(w));
        }
    }
    uint32_t others = 0;
    for (uint32_t i = 0; i < s->library->count; i++) {
        others += s->library->sections[i].kind > SECTION_ALBUMS;
    }
    put_word(w->head + 8, 0);
    put_word(w->head + 20, 4 + others);
    put(w, w->head, word(w->head + 4));
    w->songs_at = open_part(w, "mhsd", 96, SECTION_SONGS);
    open_rows(w, "mhlt");
}

int writer_finish(struct writer *w, const struct lists *lists)
{
    if (w->failed) {
        return 1;
    }
    patch(w, w->songs_at + 96 + 8, w->order->count);
    patch(w, w->songs_at + 8, place(w) - w->songs_at);
    put_albums(w);
    if (w->failed) {
        return 1;
    }
    for (uint32_t i = 0; i < w->order->count; i++) {
        struct order_song *song = &w->order->songs[i];
        const struct album *a = song->album ? &w->albums[song->album - 1] : NULL;
        song->album = a ? a->first - 1 : i;
        song->representative = a ? album_representative(a) - 1 : i;
    }
    order_sort(w->order);
    uint32_t master[2] = {random_word(w), random_word(w)};
    put_lists(w, SECTION_PODCASTS, lists, master);
    put_lists(w, SECTION_LISTS, lists, master);
    for (uint32_t i = 0; i < w->library->count && !w->failed; i++) {
        const struct section *s = &w->library->sections[i];
        if (s->kind > SECTION_ALBUMS) {
            copy(w, s->at, s->end);
        }
    }
    patch(w, 8, place(w));
    flush(w);
    if (!w->failed && w->written > FIRST_BYTES) {
        w->failed = w->out.write(w->out.handle, 0, w->first, FIRST_BYTES);
    }
    return w->failed;
}
