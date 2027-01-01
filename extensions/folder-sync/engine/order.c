// SPDX-License-Identifier: GPL-3.0-only
#include "order.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum {
    HEAD = 3,  /* a key: its letter, its length, its bytes and a zero */
    LEAST = 8, /* bytes of text that every key can have */
    ENTRY = sizeof(struct order_entry),
};

uint32_t order_bytes(uint32_t songs)
{
    uint32_t each =
        sizeof(struct order_song) + 3 * sizeof(uint32_t) + ORDER_TEXTS * (ENTRY + HEAD + LEAST + 1);
    return songs > (UINT32_MAX - 65536) / each ? UINT32_MAX : songs * each + 65536;
}

void order_begin(struct order *o, void *memory, uint32_t bytes, uint32_t songs)
{
    memset(o, 0, sizeof *o);
    o->most = songs;
    o->songs = memory;
    o->lists[0] = (uint32_t *)(o->songs + songs);
    o->lists[1] = o->lists[0] + songs;
    o->lists[2] = o->lists[1] + songs;
    o->keys = (unsigned char *)(o->lists[2] + songs);
    o->room = (uint32_t)((unsigned char *)memory + bytes - o->keys) & ~7u;
    o->entries = (struct order_entry *)((((uintptr_t)o->keys + o->room)) & ~(uintptr_t)7);
    o->room = (uint32_t)((unsigned char *)o->entries - o->keys);
    /* The first entry is the empty text. */
    memset(o->keys, 0, HEAD + 1);
    o->used = HEAD + 1;
    o->texts = 1;
    o->entries[-1].text = 0;
}

struct order_song *order_add(struct order *o)
{
    if (o->count == o->most) {
        return NULL;
    }
    struct order_song *song = &o->songs[o->count++];
    memset(song, 0, sizeof *song);
    song->album = song->representative = o->count - 1;
    return song;
}

/* Lower case for the scripts whose letters have simple pairs. */
uint32_t order_lower(uint32_t c)
{
    if (c < 128) {
        return c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    if (c < 0x100) {
        return c >= 0xc0 && c <= 0xde && c != 0xd7 ? c + 32 : c;
    }
    if (c < 0x180) {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) {
            return c + (c & 1);
        }
        return c == 0x178 ? 0xff : c == 0x130 ? 'i' : c == 0x138 || c == 0x149 || c == 0x17f ? c : c | 1;
    }
    if (c < 0x370 || c > 0x45f) {
        return c;
    }
    if (c >= 0x400) {
        return c < 0x410 ? c + 80 : c < 0x430 ? c + 32 : c;
    }
    if (c >= 0x391 && c <= 0x3ab && c != 0x3a2) {
        return c + 32;
    }
    return c == 0x386                 ? 0x3ac
           : c >= 0x388 && c <= 0x38a ? c + 37
           : c == 0x38c               ? 0x3cc
           : c == 0x38e || c == 0x38f ? c + 63
                                      : c;
}

static uint32_t upper(uint32_t c)
{
    static const uint16_t starts[] = {0, 32, 80, 37, 63};
    if (c >= 0x100 && c < 0x180) {
        return c > 0x100 && order_lower(c - 1) == c && c != 0x131 ? c - 1 : c;
    }
    for (unsigned i = 1; c < 0x460 && i < sizeof starts / sizeof *starts; i++) {
        if (c >= starts[i] && c - starts[i] != c && order_lower(c - starts[i]) == c) {
            return c - starts[i];
        }
    }
    return c == 0x3ac ? 0x386 : c == 0x3cc ? 0x38c : c == 0xff ? 0x178 : c;
}

static int is_digit(uint32_t c)
{
    return (c >= '0' && c <= '9') || c == 0xb2 || c == 0xb3 || c == 0xb9;
}

/* Signs and marks have no letter: the one behind them counts. */
static int is_letter(uint32_t c)
{
    if (c < 0xc0) {
        return (c >= 'a' && c <= 'z') || c == 0xaa || c == 0xb5 || c == 0xba;
    }
    return c != 0xd7 && c != 0xf7 && !(c >= 0x2b0 && c < 0x370) && !(c >= 0x2000 && c < 0x2e80) &&
           !(c >= 0x3000 && c < 0x3040) && !(c >= 0xd800 && c < 0xf900) && !(c >= 0xfe00 && c < 0xfe70) &&
           !(c >= 0xff00 && c < 0xff21) && !(c >= 0x1f000 && c < 0x20000);
}

void order_text(struct order *o, struct order_song *song, enum order_text which, const unsigned char *p,
                uint32_t bytes)
{
    /* What the texts still to come need at least stays free. */
    uint32_t later =
        ((o->most - o->count) * ORDER_TEXTS + (ORDER_TEXTS - 1 - which)) * (ENTRY + HEAD + LEAST + 1);
    uint32_t taken = o->used + o->texts * ENTRY + ENTRY + HEAD + 1;
    uint32_t most = o->room > later && o->room - later > taken + LEAST ? o->room - later - taken : LEAST;
    most = most < ORDER_KEY_MOST ? most : ORDER_KEY_MOST;
    unsigned char *key = o->keys + o->used, *out = key + HEAD;
    uint32_t n = 0, letter = 0, hash = 2166136261u;
    int found = 0;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = p[i] | (uint32_t)p[i + 1] << 8;
        if (c >= 0xd800 && c < 0xdc00 && i + 3 < bytes && (p[i + 3] & 0xfc) == 0xdc) {
            c = 0x10000 + ((c - 0xd800) << 10) + ((p[i + 2] | (uint32_t)p[i + 3] << 8) - 0xdc00);
            i += 2;
        }
        c = order_lower(c);
        if (!found && (is_digit(c) || is_letter(c))) {
            letter = is_digit(c) ? 0 : upper(c);
            found = 1;
        }
        uint32_t size = c < 128 ? 1 : c < 2048 ? 2 : c < 65536 ? 3 : 4;
        if (!c || n + size > most) {
            break;
        }
        static const unsigned char marks[] = {0, 0, 0xc0, 0xe0, 0xf0};
        for (uint32_t j = size; --j; c >>= 6) {
            out[n + j] = (unsigned char)(0x80 | (c & 63));
        }
        out[n] = (unsigned char)(marks[size] | c);
        for (uint32_t j = 0; j < size; j++) {
            hash = (hash ^ out[n + j]) * 16777619u;
        }
        n += size;
    }
    if (!n) {
        song->key[which] = 0;
        return;
    }
    letter = letter > 0xffff ? 0 : letter;
    key[0] = (unsigned char)letter;
    key[1] = (unsigned char)(letter >> 8);
    key[2] = (unsigned char)n;
    out[n] = 0;
    /* Songs of one album come together, so a small memory finds most texts
     * again. A text that is kept twice still gets one rank. */
    uint32_t *recent = &o->recent[(hash ^ hash >> 15) % ORDER_RECENT];
    if (!*recent || memcmp(o->keys + *recent, key, HEAD + n)) {
        o->entries[-1 - (int32_t)o->texts++].text = o->used;
        *recent = o->used;
        o->used += HEAD + n + 1;
    }
    song->key[which] = *recent;
}

/* The four bytes of a key at a depth. Zeros follow its end. */
static uint32_t part_at(const struct order *o, uint32_t text, uint32_t depth)
{
    const unsigned char *p = o->keys + text + HEAD + depth;
    uint32_t v = 0, more = 1;
    for (int i = 0; i < 4; i++) {
        more = more && *p;
        v = v << 8 | (more ? *p++ : 0);
    }
    return v;
}

struct span {
    uint32_t from, count, depth;
};

/* Sorts the numbers of the entries by their keys: a quicksort on four bytes at
 * a time. A group of equal parts goes on at the next four bytes, so no byte of
 * a shared start is compared again. The larger side waits on the stack, which
 * bounds it. */
static void sort_entries(struct order *o, struct order_entry *e)
{
    struct span stack[96];
    uint32_t waiting = 0;
    struct span now = {0, o->texts, 0};
    for (;;) {
        while (now.count > 1) {
            struct order_entry *a = e + now.from;
            uint32_t n = now.count;
            if (n <= 12) {
                for (uint32_t i = 1; i < n; i++) {
                    struct order_entry x = a[i];
                    uint32_t j = i;
                    for (; j; j--) {
                        const struct order_entry *y = &a[j - 1];
                        if (y->part < x.part ||
                            (y->part == x.part &&
                             (!(x.part & 255) || strcmp((char *)o->keys + y->text + HEAD + now.depth,
                                                        (char *)o->keys + x.text + HEAD + now.depth) <= 0))) {
                            break;
                        }
                        a[j] = *y;
                    }
                    a[j] = x;
                }
                break;
            }
            uint32_t p = a[n / 2].part, q = a[n / 4].part, r = a[n - 1 - n / 4].part;
            uint32_t pivot = p < q ? (q < r ? q : p < r ? r : p) : (p < r ? p : q < r ? r : q);
            uint32_t low = 0, at = 0, high = n;
            while (at < high) {
                struct order_entry x = a[at];
                if (x.part < pivot) {
                    a[at++] = a[low];
                    a[low++] = x;
                } else if (x.part > pivot) {
                    a[at] = a[--high];
                    a[high] = x;
                } else {
                    at++;
                }
            }
            struct span parts[3] = {{now.from, low, now.depth},
                                    {now.from + low, high - low, now.depth + 4},
                                    {now.from + high, n - high, now.depth}};
            if (pivot & 255) {
                for (uint32_t i = low; i < high; i++) {
                    a[i].part = part_at(o, a[i].text, now.depth + 4);
                }
            } else {
                parts[1].count = 0; /* these keys end here: all the same */
            }
            uint32_t big = parts[0].count > parts[1].count ? 0 : 1;
            big = parts[2].count > parts[big].count ? 2 : big;
            uint32_t mid = (big + 1) % 3, small = (big + 2) % 3;
            if (parts[mid].count < parts[small].count) {
                uint32_t t = mid;
                mid = small;
                small = t;
            }
            stack[waiting++] = parts[big];
            stack[waiting++] = parts[mid];
            now = parts[small];
        }
        if (!waiting) {
            return;
        }
        now = stack[--waiting];
    }
}

void order_sort(struct order *o)
{
    struct order_entry *e = o->entries - o->texts;
    for (uint32_t i = 0; i < o->texts; i++) {
        e[i].part = part_at(o, e[i].text, 0);
    }
    sort_entries(o, e);
    /* The head of each key gives way to its rank, its letter goes to the entry
     * of that rank. */
    const unsigned char *last = NULL;
    uint32_t rank = 0, last_size = 0;
    for (uint32_t i = 0; i < o->texts; i++) {
        unsigned char *key = o->keys + e[i].text;
        uint32_t letter = key[0] | (uint32_t)key[1] << 8, size = key[2];
        if (last && (size != last_size || memcmp(last, key + HEAD, size))) {
            rank++;
        }
        last = key + HEAD;
        last_size = size;
        key[0] = (unsigned char)rank;
        key[1] = (unsigned char)(rank >> 8);
        key[2] = (unsigned char)(rank >> 16);
        e[rank].part = letter;
    }
    for (uint32_t i = 0; i < o->count; i++) {
        for (int k = 0; k < ORDER_TEXTS; k++) {
            const unsigned char *key = o->keys + o->songs[i].key[k];
            o->songs[i].key[k] = key[0] | (uint32_t)key[1] << 8 | (uint32_t)key[2] << 16;
        }
        o->shows += o->songs[i].key[ORDER_SHOW] != 0;
    }
    o->letters = e;
    o->ranks = rank + 1;
}

enum field {
    BY_DISC = ORDER_TEXTS,
    BY_TRACK,
    BY_SEASON,
    BY_EPISODE,
    BY_GROUP,
    BY_GROUP_ALBUM,
    BY_GROUP_ARTIST
};

static uint32_t value(const struct order *o, const struct order_song *s, int field)
{
    switch (field) {
    case BY_DISC:
        return s->disc;
    case BY_TRACK:
        return s->track;
    case BY_SEASON:
        return s->season;
    case BY_EPISODE:
        return s->episode;
    case BY_GROUP:
        return s->album;
    case BY_GROUP_ALBUM:
        return o->songs[s->representative].key[ORDER_ALBUM];
    case BY_GROUP_ARTIST:
        return o->songs[s->representative].key[ORDER_ALBUM_ARTIST];
    default:
        return s->key[field];
    }
}

/* Sorts a list by one field and leaves equal songs in their order. The result
 * goes to list 1 or 2, whose number comes back. List 0 stays as it is. */
static int sort_by(struct order *o, int field, int from)
{
    uint32_t most = 0xffff;
    if (field == BY_GROUP) {
        most = o->count ? o->count - 1 : 0;
    } else if (field < ORDER_TEXTS || field == BY_GROUP_ALBUM || field == BY_GROUP_ARTIST) {
        most = o->ranks - 1;
    }
    for (uint32_t shift = 0; !shift || most >> shift; shift += 11) {
        int out = from == 1 ? 2 : 1;
        const uint32_t *a = o->lists[from];
        uint32_t *b = o->lists[out], *n = o->buckets, sum = 0;
        memset(n, 0, sizeof o->buckets);
        for (uint32_t i = 0; i < o->count; i++) {
            n[value(o, &o->songs[i], field) >> shift & (ORDER_BUCKETS - 1)]++;
        }
        for (uint32_t i = 0; i < ORDER_BUCKETS; i++) {
            uint32_t count = n[i];
            n[i] = sum;
            sum += count;
        }
        for (uint32_t i = 0; i < o->count; i++) {
            b[n[value(o, &o->songs[a[i]], field) >> shift & (ORDER_BUCKETS - 1)]++] = a[i];
        }
        from = out;
    }
    return from;
}

static int as_added(struct order *o)
{
    for (uint32_t i = 0; i < o->count; i++) {
        o->lists[1][i] = i;
    }
    return 1;
}

/* The numbers of iTunes. Songs with the same first text follow album, disc,
 * track and title. */
enum {
    TITLES = 3,
    ALBUMS = 4,
    ARTISTS = 5,
    GENRES = 7,
    COMPOSERS = 18,
    SHOWS = 29,
    SEASONS = 30,
    EPISODES = 31
};

enum { ALBUM_ARTISTS = 35, ALBUM_TRAVERSAL = 36 };

const uint32_t *order_list(struct order *o, uint32_t kind)
{
    int at;
    if (!o->based) {
        at = sort_by(o, ORDER_TITLE, as_added(o));
        at = sort_by(o, BY_TRACK, at);
        at = sort_by(o, BY_DISC, at);
        at = sort_by(o, ORDER_ALBUM, at);
        memcpy(o->lists[0], o->lists[at], o->count * sizeof(uint32_t));
        o->based = 1;
    }
    switch (kind) {
    case TITLES:
        return o->lists[sort_by(o, ORDER_TITLE, as_added(o))];
    case ALBUMS:
        return o->lists[0];
    case ARTISTS:
        return o->lists[sort_by(o, ORDER_ARTIST, 0)];
    case GENRES:
        return o->lists[sort_by(o, ORDER_GENRE, sort_by(o, ORDER_ARTIST, 0))];
    case COMPOSERS:
        return o->lists[sort_by(o, ORDER_COMPOSER, 0)];
    case ALBUM_ARTISTS:
        return o->lists[sort_by(o, ORDER_ALBUM_ARTIST, 0)];
    case ALBUM_TRAVERSAL:
        at = sort_by(o, BY_TRACK, as_added(o));
        at = sort_by(o, BY_DISC, at);
        at = sort_by(o, BY_GROUP, at);
        at = sort_by(o, BY_GROUP_ALBUM, at);
        return o->lists[sort_by(o, BY_GROUP_ARTIST, at)];
    default:
        at = as_added(o);
        if (o->shows) {
            at = sort_by(o, BY_EPISODE, at);
            at = sort_by(o, BY_SEASON, at);
            at = sort_by(o, ORDER_SHOW, at);
        }
        return o->lists[at];
    }
}

int order_letter(const struct order *o, uint32_t kind, uint32_t song)
{
    const uint32_t *key = o->songs[song].key;
    switch (kind) {
    case TITLES:
        return (int)o->letters[key[ORDER_TITLE]].part;
    case ALBUMS:
        return (int)o->letters[key[ORDER_ALBUM]].part;
    case ARTISTS:
        return (int)o->letters[key[ORDER_ARTIST]].part;
    case GENRES:
        return (int)o->letters[key[ORDER_GENRE]].part;
    case COMPOSERS:
        return (int)o->letters[key[ORDER_COMPOSER]].part;
    case SHOWS:
        return (int)o->letters[key[ORDER_SHOW]].part;
    default:
        return -1;
    }
}
