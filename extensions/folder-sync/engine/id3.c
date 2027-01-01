// SPDX-License-Identifier: GPL-3.0-only
/* ID3v1, ID3v2.2 to 2.4 and APEv2 tags. */
#include "tags_private.h"

struct frame_text {
    char id[5], old[4];
    uint8_t kind;
};
static const struct frame_text texts[] = {
    {"TIT2", "TT2", TAG_TITLE},         {"TPE1", "TP1", TAG_ARTIST},
    {"TALB", "TAL", TAG_ALBUM},         {"TPE2", "TP2", TAG_ALBUM_ARTIST},
    {"TCON", "TCO", TAG_GENRE},         {"TCOM", "TCM", TAG_COMPOSER},
    {"TSOT", "TST", TAG_SORT_TITLE},    {"TSOP", "TSP", TAG_SORT_ARTIST},
    {"TSOA", "TSA", TAG_SORT_ALBUM},    {"TSO2", "TS2", TAG_SORT_ALBUM_ARTIST},
    {"TSOC", "TSC", TAG_SORT_COMPOSER},
};

static int is(const char *id, const char *name, const char *old)
{
    return !strcmp(id, name) || !strcmp(id, old);
}

/* "(17)" is a number, "(17)Text" and "((Text" are texts. */
static const char *genre(const char *text)
{
    uint32_t n = 0;
    const char *p = text + 1;
    if (text[0] != '(') {
        return text;
    }
    if (*p == '(') {
        return p;
    }
    for (; *p >= '0' && *p <= '9' && n < 1000; p++) {
        n = n * 10 + (uint32_t)(*p - '0');
    }
    if (*p != ')' || p == text + 1) {
        return text;
    }
    return p[1] ? p + 1 : n < 148 ? genres[n] : text;
}

static void take_frame(struct song *s, const char *id, struct stream body, uint32_t size)
{
    char *text = s->small;
    int encoding = stream_get(&body);
    if (encoding < 0 || encoding > UTF8 || !size--) {
        return;
    }
    int comment = is(id, "COMM", "COM");
    if (comment || is(id, "TXXX", "TXX")) {
        char name[32];
        if (comment && (size < 3 || !stream_skip(&body, 3))) {
            return;
        }
        size -= comment ? 3 : 0;
        stream_text(&body, &size, (enum encoding)encoding, 1, name, sizeof name);
        if (size) {
            stream_text(&body, &size, (enum encoding)encoding, 0, text, 512);
            take_named(s, name, text);
        }
        return;
    }
    if (is(id, "APIC", "PIC")) {
        char type[2];
        uint32_t before = size;
        if (id[3]) {
            stream_text(&body, &size, LATIN1, 1, text, 512); /* the MIME type */
        } else if (size > 3 && stream_skip(&body, 3)) {
            size -= 3;
        }
        if (size == before || !size || !stream_copy(&body, type, 1)) {
            return;
        }
        size--;
        stream_text(&body, &size, (enum encoding)encoding, 1, text, 512);
        take_cover(s, body.kind == STREAM_PLAIN ? COVER_PLAIN : COVER_UNSYNCED, (unsigned char)type[0],
                   body.at, body.kind == STREAM_PLAIN ? size : body.end - body.at, 0);
        return;
    }
    if (id[0] != 'T') {
        return;
    }
    stream_text(&body, &size, (enum encoding)encoding, 0, text, 512);
    for (unsigned i = 0; i < sizeof texts / sizeof *texts; i++) {
        if (is(id, texts[i].id, texts[i].old)) {
            take_text(s, (enum tag_text)texts[i].kind, texts[i].kind == TAG_GENRE ? genre(text) : text);
        }
    }
    if (is(id, "TRCK", "TRK")) {
        take_pair(text, &s->out->track, &s->out->tracks);
    } else if (is(id, "TPOS", "TPA")) {
        take_pair(text, &s->out->disc, &s->out->discs);
    } else if (is(id, "TYER", "TYE") || is(id, "TDRC", "TYE")) {
        take_year(s, text);
    } else if (is(id, "TCMP", "TCP")) {
        s->out->compilation = text[0] == '1';
    }
}

static uint32_t synchsafe(const unsigned char *p)
{
    return (p[0] & 127u) << 21 | (p[1] & 127u) << 14 | (p[2] & 127u) << 7 | (p[3] & 127u);
}

static int frame_id(const unsigned char *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        if (!((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9' && i))) {
            return 0;
        }
    }
    return 1;
}

/* iTunes wrote plain sizes into ID3v2.4. The right reading leads to the next
 * frame, to padding or to the end. */
static uint32_t size_v24(struct song *s, uint32_t at, uint32_t end, const unsigned char *p)
{
    uint32_t safe = synchsafe(p), plain = be(p, 4);
    if (safe == plain) {
        return safe;
    }
    for (int i = 0; i < 2 && !((p[0] | p[1] | p[2] | p[3]) & 128 && !i); i++) {
        uint32_t size = i ? plain : safe;
        if (size == end - at) {
            return size;
        }
        const unsigned char *next =
            size < end - at && end - at - size >= 4 ? song_peek(s, at + size, 4) : NULL;
        if (next && (!next[0] || frame_id(next, 4))) {
            return size;
        }
        if (i == 0) {
            p = song_peek(s, at - 6, 4);
            if (!p) {
                return safe;
            }
        }
    }
    return (plain & 0x80808080) ? plain : safe;
}

int read_id3(struct song *s, uint32_t at, uint32_t end, uint32_t *after)
{
    const unsigned char *p = end - at >= 10 ? song_peek(s, at, 10) : NULL;
    if (!p || memcmp(p, "ID3", 3) || p[3] == 0xff || p[4] == 0xff) {
        return 0;
    }
    uint32_t version = p[3], flags = p[5], size = synchsafe(p + 6);
    int damaged = (p[6] | p[7] | p[8] | p[9]) & 128 || size > end - at - 10;
    *after = at + 10;
    if (damaged) {
        return 1; /* only the header is certain */
    }
    *after += size + (version == 4 && flags & 0x10 ? 10 : 0);
    *after = *after < end ? *after : end;
    if (version < 2 || version > 4) {
        return 1;
    }
    struct stream tag = stream_plain(s, at + 10, at + 10 + size);
    /* Before 2.4 the whole tag is unsynchronised, sizes count without it. */
    tag.kind = flags & 0x80 && version < 4 ? STREAM_UNSYNCED : STREAM_PLAIN;
    unsigned char head[10];
    if (flags & 0x40 && version > 2) {
        if (!stream_copy(&tag, head, 4) ||
            !stream_skip(&tag, version == 4 ? synchsafe(head) - 4 : be(head, 4))) {
            return 1;
        }
    }
    unsigned letters = version == 2 ? 3 : 4, header = version == 2 ? 6 : 10;
    while (stream_copy(&tag, head, header) && frame_id(head, letters)) {
        char id[5] = {0};
        memcpy(id, head, letters);
        uint32_t frame = version == 2   ? be(head + 3, 3)
                         : version == 3 ? be(head + 4, 4)
                                        : size_v24(s, tag.at, tag.end, song_peek(s, tag.at - 6, 4));
        if (s->failed || frame > tag.end - tag.at) {
            break; /* it claims more than the tag holds */
        }
        struct stream body = tag;
        uint32_t left = frame;
        int packed = 0;
        if (version == 3) {
            packed = head[9] & 0xc0;
            left -= head[9] & 0x20 && left && stream_skip(&body, 1);
        } else if (version == 4) {
            packed = head[9] & 0x0c;
            body.end = body.at + frame;
            left -= head[9] & 0x40 && left && stream_skip(&body, 1);
            if (head[9] & 1 && left >= 4 && stream_skip(&body, 4)) {
                left -= 4;
            }
            if (head[9] & 2) {
                body.kind = STREAM_UNSYNCED;
                body.after_ff = 0;
            }
        }
        if (!packed && left) {
            take_frame(s, id, body, left);
        }
        if (!stream_skip(&tag, frame)) {
            break;
        }
    }
    return 1;
}

static void read_id3v1(struct song *s, uint32_t *end)
{
    const unsigned char *p = *end >= 128 ? song_peek(s, *end - 128, 128) : NULL;
    if (!p || memcmp(p, "TAG", 3)) {
        return;
    }
    uint32_t at = *end - 128;
    unsigned track = !p[125] ? p[126] : 0, number = p[127];

    static const struct {
        uint8_t kind, at;
    } fields[] = {{TAG_TITLE, 3}, {TAG_ARTIST, 33}, {TAG_ALBUM, 63}, {TAG_TEXTS, 93}};

    for (unsigned i = 0; i < 4; i++) {
        uint32_t left = fields[i].kind == TAG_TEXTS ? 4 : 30;
        struct stream body = stream_plain(s, at + fields[i].at, at + fields[i].at + left);
        stream_text(&body, &left, LATIN1, 1, s->small, 512);
        if (fields[i].kind == TAG_TEXTS) {
            take_year(s, s->small);
        } else {
            take_text(s, (enum tag_text)fields[i].kind, s->small);
        }
    }
    s->out->track = s->out->track ? s->out->track : track;
    if (number < 148) {
        take_text(s, TAG_GENRE, genres[number]);
    }
    *end = at;
}

static void read_ape(struct song *s, uint32_t *end)
{
    static const struct {
        char name[20];
        uint8_t kind;
    } keys[] = {
        {"Title", TAG_TITLE},
        {"Artist", TAG_ARTIST},
        {"Album", TAG_ALBUM},
        {"Album Artist", TAG_ALBUM_ARTIST},
        {"AlbumArtist", TAG_ALBUM_ARTIST},
        {"Genre", TAG_GENRE},
        {"Composer", TAG_COMPOSER},
        {"TitleSort", TAG_SORT_TITLE},
        {"ArtistSort", TAG_SORT_ARTIST},
        {"AlbumSort", TAG_SORT_ALBUM},
        {"AlbumArtistSort", TAG_SORT_ALBUM_ARTIST},
        {"ComposerSort", TAG_SORT_COMPOSER},
    };

    const unsigned char *p = *end >= 32 ? song_peek(s, *end - 32, 32) : NULL;
    if (!p || memcmp(p, "APETAGEX", 8)) {
        return;
    }
    uint32_t size = le(p + 12, 4), count = le(p + 16, 4), flags = le(p + 20, 4);
    uint32_t stop = *end - 32;
    if (size < 32 || size > *end) {
        *end = stop;
        return;
    }
    uint32_t at = *end - size;
    *end = flags >> 31 && at >= 32 ? at - 32 : at;
    while (count-- && at < stop && stop - at > 8 && (p = song_peek(s, at, 8))) {
        uint32_t length = le(p, 4), kind = le(p + 4, 4) >> 1 & 3, key_left = 64;
        struct stream body = stream_plain(s, at + 8, stop);
        char key[32];
        stream_text(&body, &key_left, LATIN1, 1, key, sizeof key);
        if (!key_left || length > stop - body.at) {
            return;
        }
        at = body.at + length;
        if (kind == 1 && same_text(key, "Cover Art (Front)")) {
            uint32_t left = length;
            stream_text(&body, &left, UTF8, 1, s->small, 512); /* its file name */
            take_cover(s, COVER_PLAIN, 3, body.at, left, 0);
        }
        if (kind) {
            continue;
        }
        stream_text(&body, &length, UTF8, 0, s->small, 512);
        if (take_named(s, key, s->small)) {
            continue;
        }
        for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
            if (same_text(key, keys[i].name)) {
                take_text(s, (enum tag_text)keys[i].kind, s->small);
            }
        }
        if (same_text(key, "Track")) {
            take_pair(s->small, &s->out->track, &s->out->tracks);
        } else if (same_text(key, "Disc") || same_text(key, "Media")) {
            take_pair(s->small, &s->out->disc, &s->out->discs);
        } else if (same_text(key, "Year")) {
            take_year(s, s->small);
        } else if (same_text(key, "Compilation")) {
            s->out->compilation = s->small[0] == '1';
        }
    }
}

uint32_t read_tail_tags(struct song *s, uint32_t end)
{
    const unsigned char *p = end >= 128 ? song_peek(s, end - 128, 3) : NULL;
    uint32_t old = p && !memcmp(p, "TAG", 3) ? end : 0;
    end -= old ? 128 : 0;
    read_ape(s, &end);
    if (old) {
        uint32_t from = old;
        read_id3v1(s, &from);
    }
    return end;
}
