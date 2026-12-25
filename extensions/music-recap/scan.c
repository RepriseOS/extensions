/* SPDX-License-Identifier: GPL-3.0-only */
#include "scan.h"

static unsigned word(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

static int tracks(struct scan *s)
{
    const uint8_t *p = window_at(&s->reader, 0, 24, s->reader.length);
    if (!p || memcmp(p, "mhbd", 4))
        return 0;
    unsigned pos = word(p + 4), end = word(p + 8);
    if (pos < 24 || end > s->reader.length)
        return 0;
    while (pos < end) {
        p = window_at(&s->reader, pos, 16, end);
        if (!p || memcmp(p, "mhsd", 4))
            return 0;
        unsigned head = word(p + 4), len = word(p + 8);
        if (head < 16 || len < head || len > end - pos)
            return 0;
        if (word(p + 12) == 1) {
            s->end = pos + len;
            pos += head;
            p = window_at(&s->reader, pos, 12, s->end);
            if (!p || memcmp(p, "mhlt", 4))
                return 0;
            head = word(p + 4);
            if (head < 12 || head > s->end - pos)
                return 0;
            s->remaining = word(p + 8);
            s->pos = pos + head;
            return s->remaining <= (s->end - s->pos) / 0xd4;
        }
        pos += len;
    }
    return 0;
}

static void decode(char *dst, const uint8_t *p, unsigned bytes, unsigned encoding)
{
    unsigned n = 0;
    if (encoding == 2) {
        if (bytes >= NAME_BYTES) {
            bytes = NAME_BYTES - 1;
            while (bytes && (p[bytes] & 192) == 128)
                --bytes;
        }
        memcpy(dst, p, bytes);
        dst[bytes] = 0;
        return;
    }
    for (unsigned i = 0; i + 1 < bytes && n + 4 < NAME_BYTES; i += 2) {
        unsigned c = p[i] | p[i + 1] << 8;
        if (!c)
            break;
        if (c >= 0xd800 && c < 0xe000) {
            unsigned next = i + 3 < bytes ? p[i + 2] | p[i + 3] << 8 : 0;
            if (c < 0xdc00 && next >= 0xdc00 && next < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + next - 0xdc00;
                i += 2;
            } else
                c = 0xfffd;
        }
        if (c < 128)
            dst[n++] = c;
        else {
            if (c < 2048)
                dst[n++] = 192 | (c >> 6);
            else {
                if (c < 65536)
                    dst[n++] = 224 | (c >> 12);
                else {
                    dst[n++] = 240 | (c >> 18);
                    dst[n++] = 128 | ((c >> 12) & 63);
                }
                dst[n++] = 128 | ((c >> 6) & 63);
            }
            dst[n++] = 128 | (c & 63);
        }
    }
    dst[n] = 0;
}

static int field(struct scan *s, const struct song *song, unsigned kind, char *out)
{
    *out = 0;
    for (unsigned pos = song->pos; pos < song->end;) {
        const uint8_t *p = window_at(&s->reader, pos, 16, song->end);
        if (!p || memcmp(p, "mhod", 4))
            return 0;
        unsigned len = word(p + 8), head = word(p + 4);
        if (len < head || head < 16 || len > song->end - pos)
            return 0;
        if (word(p + 12) == kind) {
            if (len - head < 16)
                return 0;
            p = window_at(&s->reader, pos + head, 16, pos + len);
            if (!p)
                return 0;
            unsigned encoding = word(p), bytes = word(p + 4);
            if (bytes > len - head - 16)
                return 0;
            if (bytes > NAME_BYTES * 2)
                bytes = NAME_BYTES * 2;
            p = window_at(&s->reader, pos + head + 16, bytes, pos + len);
            if (!p)
                return 0;
            decode(out, p, bytes, encoding);
            break;
        }
        pos += len;
    }
    return 1;
}

static int artist_stats(struct scan *s, struct song *song)
{
    char name[NAME_BYTES];
    if (!field(s, song, 4, name))
        return 0;
    if (!*name)
        return 1;
    unsigned hash = 0;
    for (unsigned i = 0; name[i]; ++i)
        hash = hash * 31 + (uint8_t)name[i];
    struct artist **bucket = s->buckets + hash % BUCKETS;
    struct artist *a = *bucket;
    while (a && strcmp(a->name, name))
        a = a->next;
    if (!a) {
        unsigned size = (sizeof *a + strlen(name) + 8) & ~7u;
        if (!s->pool || size > sizeof s->pool->data - s->pool->used) {
            struct pool *pool = scan_alloc(sizeof *pool);
            if (!pool) {
                s->no_memory = 1;
                return 0;
            }
            pool->next = s->pool;
            pool->used = 0;
            s->pool = pool;
        }
        a = (struct artist *)((uint8_t *)s->pool->data + s->pool->used);
        s->pool->used += size;
        memset(a, 0, sizeof *a);
        memcpy(a->name, name, strlen(name) + 1);
        a->next = *bucket;
        *bucket = a;
    }
    a->total++;
    if (!song->plays)
        return 1;
    song->artist = a;
    if (!a->songs++)
        s->artists++;
    a->plays = sum(a->plays, song->plays);
    if (song->plays > a->best) {
        a->alternate = a->best;
        a->alternate_id = a->best_id;
        a->best = song->plays;
        a->best_id = song->id;
    } else if (song->plays > a->alternate) {
        a->alternate = song->plays;
        a->alternate_id = song->id;
    }
    return 1;
}

void song_name(struct scan *s, const struct song *song, char *out)
{
    if (!field(s, song, 1, out) || !*out)
        rv_copy_utf8(out, NAME_BYTES, "Untitled song");
}

static unsigned age(const struct scan *s, unsigned hfs, unsigned *last_year)
{
    if (!hfs)
        return 0;
    unsigned days = hfs / 86400, year = 1904;
    /* 32-bit HFS dates end in 2040. Every fourth year in this range is leap. */
    while (days >= 365 + (year % 4 == 0)) {
        days -= 365 + (year % 4 == 0);
        ++year;
    }
    static const unsigned ends[] = {31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    unsigned m = 1;
    while (m < 12 && days >= ends[m - 1] + (m > 1 && year % 4 == 0))
        ++m;
    unsigned day = days + 1;
    if (m > 1)
        day -= ends[m - 2] + (m > 2 && year % 4 == 0);
    *last_year = year;
    int months = (int)(12 * s->today.year + s->today.month) - (int)(12 * year + m);
    if (s->today.day < day)
        --months;
    return months > 0 ? (unsigned)months : 0;
}

static int track(struct scan *s)
{
    unsigned pos = s->pos;
    const uint8_t *p = window_at(&s->reader, pos, 0xd4, s->end);
    if (!p || memcmp(p, "mhit", 4))
        return 0;
    unsigned head = word(p + 4), len = word(p + 8);
    if (head < 0xd4 || len < head || len > s->end - pos)
        return 0;
    s->pos += len;
    if (word(p + 0xd0) != 1)
        return 1;
    /* 0x54 mirrors 0x50. Adding them would double every play. */
    struct song song = {.plays = word(p + 0x50),
                        .skips = word(p + 0x9c),
                        .pos = pos + head,
                        .end = s->pos};
    memcpy(&song.id, p + 0x70, 8);
    if (!s->songs)
        s->first = song;
    s->songs++;
    /* Reading a name can move the input window, so take all fields first. */
    unsigned year = word(p + 0x34), last = word(p + 0x58);
    if (!artist_stats(s, &song))
        return 0;
    if (song.skips > s->skipped.skips) {
        s->skipped = song;
        s->skip_tie = 0;
    } else if (song.skips == s->skipped.skips)
        s->skip_tie = 1;
    if (!song.plays)
        return 1;
    s->played++;
    s->plays = sum(s->plays, song.plays);
    song.year = year;
    if (year >= FIRST_YEAR && year < YEAR_LIMIT && year <= s->today.year) {
        unsigned i = year - FIRST_YEAR;
        s->years[i] = sum(s->years[i], song.plays);
        if (song.plays > s->decades[i / 10].plays)
            s->decades[i / 10] = song;
    }
    /* Keep two alternatives in case the song and skips slides use the leaders. */
    if (song.plays >= 5 && song.plays > s->forgotten[2].plays) {
        song.months = age(s, last, &song.last_year);
        if (song.months >= 6) {
            for (unsigned i = 0; i < 3; ++i) {
                if (song.plays <= s->forgotten[i].plays)
                    continue;
                memmove(s->forgotten + i + 1, s->forgotten + i, (2 - i) * sizeof song);
                s->forgotten[i] = song;
                break;
            }
        }
    }
    for (unsigned i = 0; i < CHOICES; ++i) {
        if (song.plays <= s->top[i].plays)
            continue;
        memmove(s->top + i + 1, s->top + i, (CHOICES - 1 - i) * sizeof song);
        s->top[i] = song;
        break;
    }
    return 1;
}

void scan_close(struct library *db)
{
    struct scan *s = db->scan;
    if (!s)
        return;
    db->scan = NULL;
    reader_close(&s->reader);
    while (s->pool) {
        struct pool *next = s->pool->next;
        scan_free(s->pool);
        s->pool = next;
    }
    scan_free(s);
}

static enum scan_result failed(struct library *db, const char *stage)
{
    struct scan *s = db->scan;
    if (!s || s->no_memory) {
        db->error = "Not enough memory.";
    } else if (db->buffered) {
        db->error = "Couldn't read your library.";
        if (!*db->detail)
            rv_format(db->detail, sizeof db->detail, "%s at byte %u", stage, s->pos);
    }
    scan_close(db);
    if (db->error)
        return SCAN_FAILED;
    db->buffered = 1;
    return SCAN_RETRY;
}

enum scan_result scan_step(struct library *db, struct recap *out,
                           struct recap_date today)
{
    struct scan *s = db->scan;
    if (!s) {
        db->detail[0] = 0;
        db->scan = s = scan_alloc(sizeof *s);
        if (!s)
            return failed(db, "Allocation");
        memset(s, 0, sizeof *s);
        s->today = today;
        if (!reader_open(&s->reader, db->self, db->buffered, db->detail) || !tracks(s))
            return failed(db, "Invalid header");
    }

    unsigned batch = db->buffered ? 64 : 256;
    while (batch-- && s->remaining) {
        unsigned pos = s->pos;
        if (!track(s)) {
            s->pos = pos;
            return failed(db, "Invalid track");
        }
        s->remaining--;
    }
    if (s->remaining)
        return SCAN_MORE;
    memset(out, 0, sizeof *out);
    build_recap(s, out);
    if (*db->detail)
        return failed(db, "Track details");
    scan_close(db);
    return SCAN_READY;
}
