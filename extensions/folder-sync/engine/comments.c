// SPDX-License-Identifier: GPL-3.0-only
/* The files of format extensions. Their first bytes say what kind of tags they
 * have. */
#include "tags_private.h"

enum { PICTURE_HEAD = 32 };

static uint32_t stream_le32(struct stream *s, int *ok)
{
    unsigned char b[4];
    *ok = stream_copy(s, b, 4);
    return *ok ? le(b, 4) : 0;
}

static void take_comment(struct song *s, const char *key, const char *value)
{
    static const struct {
        char name[20];
        uint8_t kind;
    } keys[] = {
        {"TITLE", TAG_TITLE},
        {"ARTIST", TAG_ARTIST},
        {"ALBUM", TAG_ALBUM},
        {"ALBUMARTIST", TAG_ALBUM_ARTIST},
        {"ALBUM ARTIST", TAG_ALBUM_ARTIST},
        {"GENRE", TAG_GENRE},
        {"COMPOSER", TAG_COMPOSER},
        {"TITLESORT", TAG_SORT_TITLE},
        {"ARTISTSORT", TAG_SORT_ARTIST},
        {"ALBUMSORT", TAG_SORT_ALBUM},
        {"ALBUMARTISTSORT", TAG_SORT_ALBUM_ARTIST},
        {"COMPOSERSORT", TAG_SORT_COMPOSER},
    };
    struct tags *t = s->out;
    uint32_t none = 1;
    if (take_named(s, key, value)) {
        return;
    }
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
        if (same_text(key, keys[i].name)) {
            take_text(s, (enum tag_text)keys[i].kind, value);
        }
    }
    if (same_text(key, "R128_TRACK_GAIN")) {
        take_r128(s, value);
    } else if (same_text(key, "TRACKNUMBER")) {
        take_pair(value, &t->track, &t->tracks);
    } else if (same_text(key, "DISCNUMBER")) {
        take_pair(value, &t->disc, &t->discs);
    } else if (same_text(key, "TRACKTOTAL") || same_text(key, "TOTALTRACKS")) {
        take_pair(value, &t->tracks, &none);
    } else if (same_text(key, "DISCTOTAL") || same_text(key, "TOTALDISCS")) {
        take_pair(value, &t->discs, &none);
    } else if (same_text(key, "DATE") || same_text(key, "YEAR")) {
        take_year(s, value);
    } else if (same_text(key, "COMPILATION")) {
        t->compilation = value[0] == '1';
    }
}

/* The fields of a FLAC picture block in front of its image. 0 for a bad one. */
static uint32_t picture(struct stream *b, uint32_t *type, uint32_t *skipped)
{
    unsigned char head[20];
    uint32_t mime, text;
    if (!stream_copy(b, head, 8)) {
        return 0;
    }
    *type = be(head, 4);
    mime = be(head + 4, 4);
    if (mime > 256 || !stream_skip(b, mime) || !stream_copy(b, head, 4)) {
        return 0;
    }
    text = be(head, 4);
    if (text > 65536 || !stream_skip(b, text) || !stream_copy(b, head, 20)) {
        return 0;
    }
    *skipped = PICTURE_HEAD + mime + text;
    return be(head + 16, 4);
}

/* A comment stream sits in one Ogg packet. A picture in it stays where it is:
 * the place of its text from the packet's start finds it again. */
static void read_items(struct stream *body, uint32_t packet, uint32_t before)
{
    struct song *s = body->song;
    int ok;
    uint32_t n = stream_le32(body, &ok);
    if (!ok || !stream_skip(body, n)) {
        return;
    }
    uint32_t place = before + 8 + n, count = stream_le32(body, &ok);
    while (ok && count--) {
        uint32_t length = stream_le32(body, &ok), left = length, used = 0;
        char key[32];
        int c = 0;
        if (!ok) {
            return;
        }
        while (left && (c = stream_get(body)) >= 0 && (left--, c != '=')) {
            if (used < sizeof key - 1) {
                key[used++] = (char)c;
            }
        }
        key[used] = 0;
        if (c < 0) {
            return;
        }
        if (same_text(key, "METADATA_BLOCK_PICTURE") && packet) {
            take_cover(s, COVER_OGG, 3, packet, left, place + 4 + length - left);
        } else if (c == '=' && left <= 4096) {
            stream_text(body, &left, UTF8, 0, s->small, 512);
            /* A comment that the file cuts off counts for nothing. */
            if (body->ended) {
                return;
            }
            take_comment(s, key, s->small);
        }
        if (!stream_skip(body, left)) {
            return;
        }
        place += 4 + length;
    }
}

static void read_flac(struct song *s, uint32_t at)
{
    const unsigned char *p;
    /* The comments of the format come before an ID3 tag's. */
    struct tags *t = s->out;
    int last = 0;
    memset(t, 0, sizeof *t);
    s->gain = s->norm = 0;
    for (at += 4; !last && (p = song_peek(s, at, 4));) {
        uint32_t size = be(p + 1, 3), kind = p[0] & 127;
        last = p[0] >> 7;
        at += 4;
        if (size > s->in.size - at) {
            break;
        }
        struct stream body = stream_plain(s, at, at + size);
        if (kind == 4) {
            read_items(&body, 0, 0);
        } else if (kind == 6) {
            uint32_t type, skipped, bytes = picture(&body, &type, &skipped);
            if (bytes && bytes <= body.end - body.at) {
                take_cover(s, COVER_PLAIN, type, body.at, bytes, 0);
            }
        }
        at += size;
    }
}

/* The page after this one, 0 at the end. */
static uint32_t page_after(struct song *s, uint32_t page)
{
    const unsigned char *p = song_peek(s, page, 27);
    uint32_t count = p ? p[26] : 0, size = 27 + count;
    p = p ? song_peek(s, page, size) : NULL;
    for (uint32_t i = 0; p && i < count; i++) {
        size += p[27 + i];
    }
    return p ? page + size : 0;
}

static void read_ogg(struct song *s)
{
    struct stream head = stream_ogg(s, 0, 0);
    unsigned char start[8];
    if (!stream_copy(&head, start, 7)) {
        return;
    }
    int vorbis = !memcmp(start, "\1vorbis", 7);
    if (!vorbis && memcmp(start, "OpusHea", 7)) {
        return;
    }
    /* The comments are the second packet of the stream, on the page after. */
    uint32_t page = page_after(s, 0), bytes = vorbis ? 7 : 8;
    struct stream body = {0};
    for (unsigned tries = 0; page && tries < 64; tries++, page = page_after(s, page)) {
        body = stream_ogg(s, page, 0);
        if (!body.end || body.serial == head.serial) {
            break;
        }
    }
    if (page && body.end && body.serial == head.serial && stream_copy(&body, start, bytes) &&
        !memcmp(start, vorbis ? "\3vorbis" : "OpusTags", bytes)) {
        read_items(&body, page, bytes);
    }
}

void tags_field(struct song *s, const char *name, const char *value)
{
    take_comment(s, name, value);
}

void tags_block(struct song *s, enum tags_block kind, uint32_t at, uint32_t size)
{
    uint32_t after;
    s->have = 0; /* the format's reader may have used the window */
    if (at > s->in.size || size > s->in.size - at) {
        return;
    }
    if (kind == TAGS_ID3) {
        read_id3(s, at, at + size, &after);
    } else if (kind == TAGS_COMMENTS) {
        struct stream body = stream_plain(s, at, at + size);
        read_items(&body, 0, 0);
    } else if (kind == TAGS_PICTURE) {
        take_cover(s, COVER_PLAIN, 3, at, size, 0);
    }
}

enum tags_result read_other(struct song *s)
{
    uint32_t at = 0;
    while (read_id3(s, at, s->in.size, &at)) {
    }
    const unsigned char *p = song_peek(s, at, 4);
    if (p && !memcmp(p, "fLaC", 4)) {
        read_flac(s, at);
    } else if (p && !at && !memcmp(p, "OggS", 4)) {
        read_ogg(s);
    } else if (p && !at && !memcmp(p, "RIFF", 4)) {
        read_wav(s);
    } else if (p && !at && !memcmp(p, "FORM", 4)) {
        read_aiff(s);
    } else {
        read_tail_tags(s, s->in.size);
    }
    s->out->why = NULL; /* the codec decides whether it plays */
    return TAGS_OK;
}
