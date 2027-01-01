// SPDX-License-Identifier: GPL-3.0-only
#include "row.h"
#include "records.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { MARK = 0x31534652 };

#define TYPE(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* The next character. A broken one gives U+FFFD. */
static uint32_t next_char(const unsigned char **at)
{
    const unsigned char *p = *at;
    uint32_t c = *p++, more = c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
    if (more) {
        uint32_t least = more == 1 ? 0x80 : more == 2 ? 0x800 : 0x10000;
        int bad = c < 0xc2 || c > 0xf4;
        c &= 0x3f >> more;
        for (; more && (*p & 0xc0) == 0x80; more--) {
            c = c << 6 | (*p++ & 63);
        }
        if (bad || more || c < least || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
            c = 0xfffd;
        }
    }
    *at = p;
    return c;
}

static uint32_t record(unsigned char *out, uint32_t room, uint32_t kind, const char *text, int path)
{
    const unsigned char *p = (const unsigned char *)text;
    uint32_t n = 40;
    if (room < n) {
        return 0;
    }
    memset(out, 0, n);
    if (path) {
        out[n++] = ':';
        out[n++] = 0;
    }
    while (*p) {
        uint32_t c = next_char(&p);
        c = path && c == '/' ? ':' : c;
        if (n + 4 > room) {
            return path ? 0 : n;
        }
        if (c > 0xffff) {
            uint32_t high = 0xd7c0 + (c >> 10);
            out[n++] = (unsigned char)high;
            out[n++] = (unsigned char)(high >> 8);
            c = 0xdc00 + (c & 0x3ff);
        }
        out[n++] = (unsigned char)c;
        out[n++] = (unsigned char)(c >> 8);
    }
    memcpy(out, "mhod", 4);
    put_word(out + 4, 24);
    put_word(out + 8, n);
    put_word(out + 12, kind);
    put_word(out + 24, 1);
    put_word(out + 28, n - 40);
    put_word(out + 32, 1);
    return n;
}

uint32_t text_record(unsigned char *out, uint32_t room, uint32_t kind, const char *text)
{
    return record(out, room, kind, text, 0);
}

uint32_t path_record(unsigned char *out, uint32_t room, const char *path)
{
    return record(out, room, 2, path, 1);
}

/* ---- TV episodes ---- */

static int digit(char c)
{
    return c >= '0' && c <= '9';
}

static uint32_t number(const char **at)
{
    uint32_t v = 0;
    for (; digit(**at); ++*at) {
        v = v < 10000 ? v * 10 + (uint32_t)(**at - '0') : v;
    }
    return v;
}

/* "S02E03" or "2x03" at p. */
static const char *numbered(const char *p, uint32_t *season, uint32_t *episode)
{
    int letters = (*p | 32) == 's' && digit(p[1]);
    const char *q = p + letters;
    if (!digit(*q)) {
        return NULL;
    }
    uint32_t first = number(&q);
    if ((*q | 32) != (letters ? 'e' : 'x') || !digit(q[1])) {
        return NULL;
    }
    q++;
    *episode = number(&q);
    *season = first;
    return q;
}

static void take(char *out, uint32_t room, const char *from, uint32_t n)
{
    while (n && (*from == ' ' || *from == '-' || *from == '_' || *from == '.')) {
        from++;
        n--;
    }
    while (n && from[n - 1] == ' ') {
        n--;
    }
    if (n >= room) {
        /* Not within a character. */
        for (n = room - 1; n && ((unsigned char)from[n] & 0xc0) == 0x80; n--) {
        }
    }
    memcpy(out, from, n);
    out[n] = 0;
}

static uint32_t decimal(char *out, uint32_t v, uint32_t width)
{
    char digits[10];
    uint32_t n = 0, at = 0;
    do {
        digits[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v || n < width);
    while (n) {
        out[at++] = digits[--n];
    }
    out[at] = 0;
    return at;
}

void row_episode(const char *path, struct tags *t)
{
    static const char word_season[] = "season ";
    const char *name = path, *show = NULL, *folder = path, *end, *p;
    for (p = path; *p; p++) {
        if (*p == '/') {
            folder = name;
            name = p + 1;
            show = show ? show : name;
        }
    }
    for (end = p; end > name && *end != '.'; end--) {
    }
    end = end > name ? end : p;
    uint32_t season = 0, episode = 0;
    show = show ? show : name;
    for (p = folder; name - p > 7; p++) {
        uint32_t i = 0;
        while (i < 7 && (p[i] | 32) == word_season[i]) {
            i++;
        }
        const char *q = p + 7;
        if (i == 7 && digit(*q) && (p == folder || p[-1] == ' ')) {
            season = number(&q);
            break;
        }
    }
    const char *title = NULL;
    for (p = name; p < end && !title; p++) {
        if (p == name || !digit(p[-1])) {
            title = numbered(p, &season, &episode);
        }
    }
    if (!title && digit(*name)) {
        title = name;
        episode = number(&title);
    }
    t->season = season ? season : 1;
    t->episode = episode ? episode : 1;
    t->track = t->episode;
    t->tracks = t->disc = t->discs = 0;
    take(t->text[TAG_TITLE], sizeof t->text[0], title ? title : name,
         (uint32_t)(end - (title ? title : name)));
    if (!t->text[TAG_TITLE][0]) {
        take(t->text[TAG_TITLE], sizeof t->text[0], name, (uint32_t)(end - name));
    }
    /* A file next to the show folders is a show of its own. */
    uint32_t n = (uint32_t)(end - name);
    if (show != name) {
        for (n = 0; show[n] != '/'; n++) {
        }
    }
    take(t->text[TAG_SHOW], sizeof t->text[0] - 32, show, n);
    memcpy(t->text[TAG_ARTIST], t->text[TAG_SHOW], sizeof t->text[0]);
    memcpy(t->text[TAG_ALBUM], t->text[TAG_SHOW], sizeof t->text[0]);
    n = (uint32_t)strlen(t->text[TAG_ALBUM]);
    memcpy(t->text[TAG_ALBUM] + n, ", Season ", 10);
    decimal(t->text[TAG_ALBUM] + n + 9, t->season, 1);
    char *e = t->text[TAG_EPISODE];
    *e++ = 'S';
    e += decimal(e, t->season, 2);
    *e++ = 'E';
    decimal(e, t->episode, 2);
    t->text[TAG_ALBUM_ARTIST][0] = t->text[TAG_GENRE][0] = t->text[TAG_COMPOSER][0] = 0;
}

/* ---- The row ---- */

static const char *kind_name(uint32_t type, const struct tags *t, char *room)
{
    switch (type) {
    case TYPE('M', 'P', '3', ' '):
        return "MPEG audio file";
    case TYPE('M', '4', 'A', ' '):
    case TYPE('M', '4', 'B', ' '):
        return t->bits ? "Apple Lossless audio file" : "AAC audio file";
    case TYPE('M', '4', 'V', ' '):
        return "MPEG-4 video file";
    case TYPE('O', 'G', 'G', ' '):
        return "Vorbis audio file";
    case TYPE('O', 'P', 'U', 'S'):
        return "Opus audio file";
    case TYPE('W', 'V', ' ', ' '):
        return "WavPack audio file";
    default:
        break;
    }
    uint32_t n = 0;
    for (; n < 4 && (type >> (24 - 8 * n) & 255) != ' '; n++) {
        room[n] = (char)(type >> (24 - 8 * n));
    }
    memcpy(room + n, " audio file", 12);
    return room;
}

/* The bits of a whole number as a float. */
static uint32_t as_float(uint32_t v)
{
    uint32_t power = 0;
    if (!v) {
        return 0;
    }
    while (v >> power > 1) {
        power++;
    }
    uint32_t part = power > 23 ? v >> (power - 23) : v << (23 - power);
    return (power + 127) << 23 | (part & 0x7fffff);
}

static void keep_history(unsigned char *out, const unsigned char *old, uint32_t bytes)
{
    /* ID, rating, plays, dates and what the owner set. */
    static const uint8_t kept[][2] = {{0x10, 4}, {0x1f, 1}, {0x40, 4}, {0x50, 12}, {0x68, 8}, {0x70, 12},
                                      {0x98, 4}, {0x9c, 4}, {0xa0, 4}, {0xa5, 2},  {0xb2, 1}};
    for (unsigned i = 0; i < sizeof kept / sizeof *kept; i++) {
        if ((uint32_t)kept[i][0] + kept[i][1] <= bytes) {
            memcpy(out + kept[i][0], old + kept[i][0], kept[i][1]);
        }
    }
    /* The word at 0x260 is the Sound Check value that came from the tags.
     * Another value is from iTunes and stays. */
    uint32_t sound = word(old + 0x4c);
    int ours = bytes >= 0x264 && word(old + 0x258) == MARK && word(old + 0x260) == sound &&
               (word(old + 0x25c) & 0xffff) >= MARK_SOUND_CHECK;
    if (sound && !ours) {
        put_word(out + 0x4c, sound);
        put_word(out + 0x260, 0);
    }
}

uint32_t row_build(unsigned char *out, const struct row_file *f, const struct tags *t)
{
    static const uint8_t texts[][2] = {
        {1, TAG_TITLE}, {4, TAG_ARTIST}, {22, TAG_ALBUM_ARTIST}, {12, TAG_COMPOSER},
        {3, TAG_ALBUM}, {5, TAG_GENRE},  {19, TAG_SHOW},         {20, TAG_EPISODE},
    };
    unsigned char *h = out;
    uint32_t mark = MARK_VERSION | MARK_READ | MARK_NO_COVER;
    char title[512], kind[20];
    memset(h, 0, ROW_HEAD);
    memcpy(h, "mhit", 4);
    put_word(h + 4, ROW_HEAD);
    h[0x14] = 1;
    put_word(h + 0x18, f->type);
    int mpeg = f->type == TYPE('M', 'P', '3', ' ');
    h[0x1c] = f->extension || (mpeg && t->variable);
    h[0x1d] = f->extension || mpeg;
    put_word(h + 0x20, f->modified);
    put_word(h + 0x24, f->size);
    put_word(h + 0x28, t->duration);
    put_word(h + 0x2c, t->track);
    put_word(h + 0x30, t->tracks);
    put_word(h + 0x5c, t->disc);
    put_word(h + 0x60, t->discs);
    put_word(h + 0x68, f->added);
    h[0x78] = 1;
    h[0x100] = 1;
    put_word(h + 0x12c, f->size);
    put_word(h + 0x168, 1);
    put_word(h + 0x1e0, 127);
    h[0xb2] = 2;
    if (t->video) {
        h[0xb1] = 1;
        put_word(h + 0xd0, 0x40);
        put_word(h + 0xd4, t->season);
        put_word(h + 0xd8, t->episode);
        mark = MARK_VERSION;
    } else {
        h[0x1e] = t->compilation != 0;
        put_word(h + 0x34, t->year);
        put_word(h + 0x38, t->bitrate);
        put_word(h + 0x3c, t->rate << 16);
        put_word(h + 0x4c, t->sound_check);
        put_word(h + 0x88, as_float(t->rate));
        put_word(h + 0xb8, t->start_padding);
        put_word(h + 0xbc, (uint32_t)t->samples);
        put_word(h + 0xc0, (uint32_t)(t->samples >> 32));
        put_word(h + 0xc8, t->end_padding);
        put_word(h + 0xd0, 1);
        put_word(h + 0xf8, t->gapless_bytes);
        put_word(h + 0x134, 0x80808080);
        put_word(h + 0x138, 0x8080);
        mark |= t->text[TAG_TITLE][0] ? 0 : MARK_NO_TITLE;
        mark |= t->text[TAG_ALBUM][0] ? 0 : MARK_NO_ALBUM;
        mark |= t->text[TAG_ARTIST][0] || t->text[TAG_ALBUM_ARTIST][0] ? 0 : MARK_NO_ARTIST;
    }
    put_word(h + 0x258, MARK);
    put_word(h + 0x25c, mark);
    put_word(h + 0x260, t->video ? 0 : t->sound_check);
    if (f->old) {
        keep_history(h, f->old, f->old_bytes);
        if (f->old_bytes >= 0x124) {
            /* The writer keeps this album only if its grouping texts still match. */
            put_word(h + 0x120, word(f->old + 0x120));
        }
    }
    uint32_t n = ROW_HEAD, fields = 0, one;
    for (unsigned i = 0; i < sizeof texts / sizeof *texts; i++) {
        const char *text = t->text[texts[i][1]];
        if (!*text && texts[i][1] == TAG_TITLE) {
            const char *name = f->path, *end = NULL;
            for (const char *p = f->path; *p; p++) {
                name = *p == '/' ? p + 1 : name;
                end = *p == '.' ? p : *p == '/' ? NULL : end;
            }
            take(title, sizeof title, name,
                 (uint32_t)((end && end != name ? end : name + strlen(name)) - name));
            text = title;
        } else if (!*text && texts[i][1] == TAG_ALBUM_ARTIST && !t->video) {
            text = t->text[TAG_ARTIST];
        } else if (!*text && texts[i][1] == TAG_ARTIST) {
            text = t->text[TAG_ALBUM_ARTIST];
        }
        if (*text && (t->video || texts[i][0] < 19 || texts[i][0] > 20)) {
            n += text_record(out + n, 40 + 1024, texts[i][0], text);
            fields++;
        }
    }
    n += text_record(out + n, 40 + 1024, 6, kind_name(f->type, t, kind));
    one = path_record(out + n, 40 + 1024, f->path);
    put_word(h + 8, n + one);
    put_word(h + 12, fields + 2);
    return one ? n + one : 0;
}

void row_cover(unsigned char *head, uint32_t id, uint32_t bytes)
{
    head[0x7c] = head[0xa4] = id != 0;
    head[0x7d] = 0;
    put_word(head + 0x80, bytes);
    put_word(head + 0x160, id);
}
