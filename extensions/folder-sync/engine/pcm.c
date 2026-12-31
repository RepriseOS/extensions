// SPDX-License-Identifier: GPL-3.0-only
/* WAV and AIFF files. */
#include "tags_private.h"

#define CHUNK(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))

static void read_info(struct song *s, uint32_t at, uint32_t end)
{
    static const struct {
        uint32_t chunk;
        uint8_t kind;
    } keys[] = {{CHUNK('I', 'N', 'A', 'M'), TAG_TITLE},
                {CHUNK('I', 'A', 'R', 'T'), TAG_ARTIST},
                {CHUNK('I', 'P', 'R', 'D'), TAG_ALBUM},
                {CHUNK('I', 'G', 'N', 'R'), TAG_GENRE}};

    while (at < end && end - at >= 8) {
        const unsigned char *p = song_peek(s, at, 8);
        uint32_t kind = p ? be(p, 4) : 0, size = p ? le(p + 4, 4) : 0;
        if (!p || size > end - at - 8) {
            return;
        }
        uint32_t left = size;
        struct stream body = stream_plain(s, at + 8, at + 8 + size);
        stream_text(&body, &left, LATIN1, 1, s->small, 512);
        for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
            if (keys[i].chunk == kind) {
                take_text(s, (enum tag_text)keys[i].kind, s->small);
            }
        }
        if (kind == CHUNK('I', 'C', 'R', 'D')) {
            take_year(s, s->small);
        } else if (kind == CHUNK('I', 'T', 'R', 'K')) {
            take_pair(s->small, &s->out->track, &s->out->tracks);
        }
        at += 8 + size;
        at += size & 1 && at < end;
    }
}

/* An 80-bit float that holds a whole number. */
static uint32_t extended(const unsigned char *p)
{
    uint32_t power = be(p, 2);
    return power < 16383 || power > 16383 + 31 ? 0 : be(p + 2, 4) >> (16383 + 31 - power);
}

static enum tags_result read_chunks(struct song *s, int aiff)
{
    struct tags *t = s->out;
    const unsigned char *p = song_peek(s, 0, 12);
    uint32_t type = p ? be(p + 8, 4) : 0, form = 0, frame = 0, bytes = 0, frames = 0, info = 0, info_end = 0;
    int packed = type == CHUNK('A', 'I', 'F', 'C');
    if (!p || be(p, 4) != (aiff ? CHUNK('F', 'O', 'R', 'M') : CHUNK('R', 'I', 'F', 'F')) ||
        (aiff ? type != CHUNK('A', 'I', 'F', 'F') && !packed : type != CHUNK('W', 'A', 'V', 'E'))) {
        return refuse(s, TAGS_NO_AUDIO, "no RIFF or AIFF header");
    }
    for (uint32_t at = 12, end = s->in.size; at < end && end - at >= 8;) {
        p = song_peek(s, at, 8);
        uint32_t kind = p ? be(p, 4) : 0, size = p ? (aiff ? be(p + 4, 4) : le(p + 4, 4)) : 0;
        uint32_t body = at + 8, room = end - body, have = size < room ? size : room, after;
        if (!p) {
            break;
        }
        if (kind == CHUNK('f', 'm', 't', ' ') && have >= 16 &&
            (p = song_peek(s, body, have < 26 ? 16 : 26))) {
            form = le(p, 2);
            t->channels = le(p + 2, 2);
            t->rate = le(p + 4, 4);
            frame = le(p + 12, 2);
            t->bits = le(p + 14, 2);
            form = form == 0xfffe && have >= 26 ? le(p + 24, 2) : form;
        } else if (kind == CHUNK('C', 'O', 'M', 'M') && have >= 18 &&
                   (p = song_peek(s, body, packed && have >= 22 ? 22 : 18))) {
            t->channels = be(p, 2);
            frames = be(p + 2, 4);
            t->bits = be(p + 6, 2);
            t->rate = extended(p + 8);
            form = 1;
            if (packed && have >= 22) {
                uint32_t codec = be(p + 18, 4);
                form = codec == CHUNK('N', 'O', 'N', 'E') || codec == CHUNK('s', 'o', 'w', 't');
            }
        } else if (kind == CHUNK('d', 'a', 't', 'a') || kind == CHUNK('S', 'S', 'N', 'D')) {
            bytes = bytes ? bytes : have;
        } else if (kind == CHUNK('L', 'I', 'S', 'T') && have >= 4 && (p = song_peek(s, body, 4)) &&
                   be(p, 4) == CHUNK('I', 'N', 'F', 'O')) {
            info = body + 4;
            info_end = body + have;
        } else if (kind == CHUNK('i', 'd', '3', ' ') || kind == CHUNK('I', 'D', '3', ' ')) {
            read_id3(s, body, body + have, &after);
        } else if (kind == CHUNK('N', 'A', 'M', 'E') || kind == CHUNK('A', 'U', 'T', 'H')) {
            uint32_t left = have;
            struct stream text = stream_plain(s, body, body + have);
            stream_text(&text, &left, LATIN1, 1, s->small, 512);
            take_text(s, kind == CHUNK('N', 'A', 'M', 'E') ? TAG_TITLE : TAG_ARTIST, s->small);
        }
        if (size >= room) {
            break;
        }
        at = body + size + (size & 1);
    }
    if (info) {
        read_info(s, info, info_end); /* the ID3 tag knows more */
    }
    if (!form || !t->rate || !t->channels || !bytes) {
        return refuse(s, TAGS_NO_AUDIO, "no format or no samples");
    }
    t->samples = aiff ? frames : frame ? bytes / frame : 0;
    t->duration = (uint32_t)(t->samples * 1000 / t->rate);
    t->bitrate = (uint32_t)((uint64_t)t->rate * t->channels * t->bits / 1000);
    if (form != 1 || t->bits != 16 || t->channels > 2 || t->rate < 8000 || t->rate > 48000) {
        return refuse(s, TAGS_REFUSED, "other than 16-bit PCM up to 48 kHz");
    }
    return TAGS_OK;
}

enum tags_result read_wav(struct song *s)
{
    return read_chunks(s, 0);
}

enum tags_result read_aiff(struct song *s)
{
    return read_chunks(s, 1);
}
