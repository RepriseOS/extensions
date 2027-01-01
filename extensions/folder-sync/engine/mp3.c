// SPDX-License-Identifier: GPL-3.0-only
/* MPEG audio layer III: its length, encoder padding and gapless data. */
#include "tags_private.h"

enum {
    SEARCH = 1 << 19,    /* junk between a tag and the first frame */
    DECODER_DELAY = 529, /* samples a decoder adds in front */
    LAST_FRAMES = 8,
    FRAME_MOST = 1441,
};

struct frame {
    uint32_t bytes, rate, bitrate, samples, channels;
    uint32_t side; /* bytes of side information */
};

static int frame_at(const unsigned char *p, struct frame *f)
{
    static const uint16_t bitrates[2][15] = {
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
    };
    static const uint16_t rates[3] = {44100, 48000, 32000};
    uint32_t version = p[1] >> 3 & 3, index = p[2] >> 4, rate = p[2] >> 2 & 3;
    if (p[0] != 0xff || (p[1] & 0xe6) != 0xe2 || version == 1 || !index || index == 15 || rate == 3 ||
        (p[3] & 3) == 2) {
        return 0;
    }
    int low = version != 3, mono = p[3] >> 6 == 3;
    f->rate = rates[rate] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
    f->bitrate = bitrates[low][index];
    f->samples = low ? 576 : 1152;
    f->channels = mono ? 1 : 2;
    f->bytes = f->samples / 8 * f->bitrate * 1000 / f->rate + (p[2] >> 1 & 1);
    f->side = low ? (mono ? 9 : 17) : (mono ? 17 : 32);
    return 1;
}

/* A frame of the same stream: one version, one rate. */
static int alike(const unsigned char *p, const unsigned char head[4], struct frame *f)
{
    return frame_at(p, f) && !((p[1] ^ head[1]) & 0x18) && !((p[2] ^ head[2]) & 0x0c);
}

/* The first frame that another one or the end of the audio follows. */
static int first_frame(struct song *s, uint32_t *at, uint32_t end, unsigned char head[4], struct frame *f)
{
    uint32_t limit = end - *at > SEARCH ? *at + SEARCH : end;
    while (*at < limit && end - *at >= 4) {
        uint32_t n = end - *at < 4096 ? end - *at : 4096;
        const unsigned char *p = song_peek(s, *at, n);
        if (!p) {
            return 0;
        }
        uint32_t skip = 0;
        while (skip < n - 3 && p[skip] != 0xff) {
            skip++;
        }
        *at += skip;
        if (skip == n - 3) {
            continue;
        }
        struct frame next;
        memcpy(head, p + skip, 4);
        if (frame_at(head, f) && f->bytes <= end - *at) {
            uint32_t after = *at + f->bytes;
            if (after == end || (end - after >= 4 && (p = song_peek(s, after, 4)) && alike(p, head, &next))) {
                return 1;
            }
        }
        ++*at;
    }
    return 0;
}

/* Where the eighth frame before the end starts, 0 when the last frames do not
 * lead up to it. */
static uint32_t last_frames(struct song *s, uint32_t first, uint32_t end, const unsigned char head[4])
{
    uint32_t span = LAST_FRAMES * FRAME_MOST, from = end - first > span ? end - span : first;
    const unsigned char *p = song_peek(s, from, end - from);
    for (; p && from < end && end - from >= 4; from++, p++) {
        uint32_t starts[LAST_FRAMES], count = 0, at = 0, left = end - from;
        struct frame f;
        while (left - at >= 4 && alike(p + at, head, &f) && f.bytes <= left - at) {
            starts[count++ % LAST_FRAMES] = from + at;
            at += f.bytes;
        }
        if (at == left && count >= LAST_FRAMES) {
            return starts[count % LAST_FRAMES];
        }
    }
    return 0;
}

struct info {
    uint32_t frames, bytes; /* 0 for unknown */
    uint32_t start, end;    /* padding */
    int padded, variable;
};

static void read_info(struct song *s, uint32_t at, const struct frame *f, struct info *i)
{
    memset(i, 0, sizeof *i);
    const unsigned char *p = f->bytes >= 4 + 32 + 26 ? song_peek(s, at, f->bytes) : NULL;
    if (p && !memcmp(p + 36, "VBRI", 4)) {
        i->variable = 1;
        i->bytes = be(p + 46, 4);
        i->frames = be(p + 50, 4);
        return;
    }
    uint32_t tag = 4 + f->side;
    if (!p || f->bytes < tag + 8 || (memcmp(p + tag, "Xing", 4) && memcmp(p + tag, "Info", 4))) {
        return;
    }
    i->variable = p[tag] == 'X';
    uint32_t fields = be(p + tag + 4, 4), next = tag + 8;
    uint32_t need =
        (fields & 1) * 4 + (fields >> 1 & 1) * 4 + (fields >> 2 & 1) * 100 + (fields >> 3 & 1) * 4;
    if (need > f->bytes - next) {
        return;
    }
    if (fields & 1) {
        i->frames = be(p + next, 4);
        next += 4;
    }
    if (fields & 2) {
        i->bytes = be(p + next, 4);
        next += 4;
    }
    next += (fields >> 2 & 1) * 100 + (fields >> 3 & 1) * 4;
    /* The encoder's name, then its delay and padding in 12 bits each. */
    if (!(fields & ~15u) && f->bytes - next >= 24 &&
        (!memcmp(p + next, "LAME", 4) || !memcmp(p + next, "Lavc", 4) || !memcmp(p + next, "Lavf", 4))) {
        uint32_t both = be(p + next + 21, 3);
        i->start = both >> 12;
        i->end = both & 0xfff;
        i->padded = 1;
    }
}

/* The mean bitrate of the frames that the window holds. */
static uint32_t sample_bitrate(struct song *s, uint32_t at, uint32_t end, const unsigned char head[4])
{
    uint32_t n = end - at < TAGS_PEEK ? end - at : TAGS_PEEK, sum = 0, count = 0, pos = 0;
    const unsigned char *p = song_peek(s, at, n);
    struct frame f;
    while (p && n - pos >= 4 && alike(p + pos, head, &f)) {
        sum += f.bitrate;
        count++;
        if (f.bytes > n - pos) {
            break;
        }
        pos += f.bytes;
    }
    return count ? (sum + count / 2) / count : 0;
}

enum tags_result read_mp3(struct song *s)
{
    struct tags *t = s->out;
    unsigned char head[4];
    struct frame f;
    struct info i;
    uint32_t at = 0, file = s->in.size;
    while (read_id3(s, at, file, &at)) {
    }
    if (!first_frame(s, &at, file, head, &f)) {
        return refuse(s, TAGS_NO_AUDIO, "no MPEG frame");
    }
    read_info(s, at, &f, &i);
    t->rate = f.rate;
    t->channels = f.channels;
    t->variable = (uint8_t)i.variable;
    /* While the start is in the window. */
    uint32_t guess = i.frames ? 0 : sample_bitrate(s, at, file, head);
    uint32_t end = read_tail_tags(s, file), bytes = end > at ? end - at : 0;
    if (!i.frames || i.frames > UINT32_MAX / f.samples) {
        t->bitrate = guess;
        t->duration = guess ? (uint32_t)((uint64_t)bytes * 8 / guess) : 0;
        return TAGS_OK;
    }
    uint64_t whole = (uint64_t)i.frames * f.samples;
    t->samples = whole;
    t->duration = (uint32_t)(whole * 1000 / f.rate);
    if (t->duration) {
        t->bitrate = (uint32_t)((uint64_t)(i.bytes ? i.bytes : bytes) * 8 / t->duration);
    }
    /* Gapless playback needs the padding and a file that ends where it should.
     * i.bytes counts the frame that holds it. */
    uint32_t padding = i.start + i.end, stop = at + i.bytes;
    if (!i.padded || !i.bytes || i.bytes > file - at || i.end < DECODER_DELAY || padding >= whole ||
        i.frames < LAST_FRAMES) {
        return TAGS_OK;
    }
    uint32_t last = last_frames(s, at + f.bytes, stop, head);
    if (last) {
        t->start_padding = i.start;
        t->end_padding = i.end;
        t->samples = whole - padding;
        t->gapless_bytes = last - at;
    }
    return TAGS_OK;
}
