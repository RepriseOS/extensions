// SPDX-License-Identifier: GPL-3.0-only
/* MP4 files: AAC, ALAC and H.264, with the tags that iTunes writes. */
#include "tags_private.h"

#define BOX(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))

/* The first track that plays. */
struct media {
    uint32_t scale, ticks; /* its media header */
    uint32_t edits, edit_at, edit_ticks;
    uint32_t table_ticks; /* from the sample times */
    uint32_t entry_rate, config_rate, channels, bits;
    uint8_t audio, video, other;
    const char *refused;
};

struct movie {
    struct song *s;
    struct media now, audio, video;
    uint32_t scale, ticks;
    uint32_t start, end;
    uint64_t samples; /* of the iTunSMPB comment */
    uint8_t moov, tables, padded;
};

static uint32_t bits(const unsigned char *p, uint32_t have, uint32_t *at, uint32_t n)
{
    uint32_t v = 0;
    for (; n--; ++*at) {
        v = v << 1 | (*at / 8 < have ? p[*at / 8] >> (7 - *at % 8) & 1u : 0);
    }
    return v;
}

static uint32_t object_type(const unsigned char *p, uint32_t have, uint32_t *at)
{
    uint32_t type = bits(p, have, at, 5);
    return type == 31 ? 32 + bits(p, have, at, 6) : type;
}

static uint32_t config_rate(const unsigned char *p, uint32_t have, uint32_t *at)
{
    static const uint32_t rates[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                       22050, 16000, 12000, 11025, 8000,  7350};
    uint32_t index = bits(p, have, at, 4);
    return index == 15 ? bits(p, have, at, 24) : rates[index];
}

/* AudioSpecificConfig */
static void read_config(struct media *m, const unsigned char *p, uint32_t have)
{
    uint32_t at = 0, type = object_type(p, have, &at);
    m->config_rate = config_rate(p, have, &at);
    uint32_t channels = bits(p, have, &at, 4);
    if (type == 42) {
        m->refused = "xHE-AAC (USAC)";
    }
    if (channels) {
        m->channels = channels == 7 ? 8 : channels;
    }
}

/* The descriptors of an esds box: each has a tag and a size of 1 to 4 bytes. */
static void read_esds(struct song *s, struct media *m, uint32_t at, uint32_t end)
{
    for (at += 4; at < end;) {
        const unsigned char *p = song_peek(s, at, end - at < 6 ? end - at : 6);
        uint32_t size = 0, n = 1;
        if (!p || end - at < 2) {
            return;
        }
        do {
            size = size << 7 | (p[n] & 127);
        } while (p[n++] & 128 && n < 5 && n < end - at);
        uint32_t tag = p[0], body = at + n;
        if (size > end - body) {
            return;
        }
        if (tag == 3) {
            p = size >= 3 ? song_peek(s, body, 3) : NULL;
            if (!p) {
                return;
            }
            at = body + 3 + (p[2] >> 7) * 2 + (p[2] >> 5 & 1) * 2;
            if (p[2] & 0x40) {
                p = song_peek(s, at, 1);
                at += p ? 1 + *p : 1;
            }
        } else if (tag == 4) {
            at = body + 13; /* the configuration is inside */
        } else {
            if (tag == 5 && size >= 2 && size <= 64 && (p = song_peek(s, body, size))) {
                read_config(m, p, size);
            }
            at = body + size;
        }
    }
}

static void read_alac(struct media *m, const unsigned char *p, uint32_t size)
{
    if (size < 28) {
        return;
    }
    m->bits = p[9];
    m->channels = p[13];
    m->config_rate = m->entry_rate = be(p + 24, 4);
    if ((m->bits != 16 && m->bits != 24) || m->channels < 1 || m->channels > 2) {
        m->refused = "ALAC with other than 16 or 24 bits or more than 2 channels";
    } else if (m->config_rate > 48000) {
        m->refused = "ALAC above 48 kHz";
    }
}

/* The boxes behind the fields of an audio sample entry. */
static void read_audio(struct song *s, struct media *m, uint32_t at, uint32_t end, int depth)
{
    while (at < end && end - at >= 8) {
        const unsigned char *p = song_peek(s, at, 8);
        uint32_t size = p ? be(p, 4) : 0, kind = p ? be(p + 4, 4) : 0;
        if (size < 8 || size > end - at) {
            return;
        }
        if (kind == BOX('e', 's', 'd', 's')) {
            read_esds(s, m, at + 8, at + size);
        } else if (kind == BOX('a', 'l', 'a', 'c') &&
                   (p = song_peek(s, at + 8, size - 8 < 28 ? size - 8 : 28))) {
            read_alac(m, p, size - 8);
        } else if (kind == BOX('w', 'a', 'v', 'e') && !depth) {
            read_audio(s, m, at + 8, at + size, 1);
        }
        at += size;
    }
}

static void read_video(struct song *s, struct media *m, uint32_t at, uint32_t end)
{
    const unsigned char *p = song_peek(s, at, 28);
    uint32_t width = p ? be(p + 24, 2) : 0, height = p ? be(p + 26, 2) : 0;
    m->refused = "H.264 without its settings";
    for (at += 78; at < end && end - at >= 8;) {
        p = song_peek(s, at, 8);
        uint32_t size = p ? be(p, 4) : 0;
        if (size < 8 || size > end - at) {
            return;
        }
        if (be(p + 4, 4) == BOX('a', 'v', 'c', 'C') && size >= 12 && (p = song_peek(s, at + 8, 4))) {
            m->refused = p[1] != 66                    ? "H.264 other than Baseline"
                         : p[3] > 30                   ? "H.264 above level 3.0"
                         : width > 720 || height > 576 ? "a picture above 720 x 576"
                                                       : NULL;
        }
        at += size;
    }
}

static void read_samples(struct movie *m, uint32_t at, uint32_t end)
{
    struct song *s = m->s;
    struct media *now = &m->now;
    const unsigned char *p = end - at >= 8 ? song_peek(s, at, 8) : NULL;
    uint32_t count = p ? be(p + 4, 4) : 0;
    count += !count; /* some writers leave the count at zero */
    m->tables = 1;
    for (at += 8; count-- && at < end && end - at >= 16;) {
        p = song_peek(s, at, 16);
        uint32_t size = p ? be(p, 4) : 0, kind = p ? be(p + 4, 4) : 0, stop = at + size;
        if (size < 16 || size > end - at) {
            return;
        }
        int sound = kind == BOX('m', 'p', '4', 'a') || kind == BOX('a', 'l', 'a', 'c') ||
                    kind == BOX('d', 'r', 'm', 's');
        if (sound && size >= 36 && !now->audio && (p = song_peek(s, at, 36))) {
            uint32_t version = be(p + 16, 2);
            now->audio = 1;
            now->channels = be(p + 24, 2);
            now->entry_rate = be(p + 32, 2);
            now->refused = kind == BOX('d', 'r', 'm', 's') ? "a protected song" : NULL;
            read_audio(s, now, at + 36 + (version == 1 ? 16 : version == 2 ? 36 : 0), stop, 0);
        } else if (kind == BOX('a', 'v', 'c', '1') && size >= 86 && !now->video) {
            now->video = 1;
            read_video(s, now, at + 8, stop);
        } else {
            now->other = 1;
        }
        at = stop;
    }
}

static void read_times(struct movie *m, uint32_t at, uint32_t end)
{
    const unsigned char *p = end - at >= 8 ? song_peek(m->s, at, 8) : NULL;
    uint32_t count = p ? be(p + 4, 4) : 0;
    uint64_t ticks = 0;
    for (at += 8; count-- && at < end && end - at >= 8 && (p = song_peek(m->s, at, 8)); at += 8) {
        ticks += (uint64_t)be(p, 4) * be(p + 4, 4);
    }
    m->now.table_ticks = ticks > UINT32_MAX ? 0 : (uint32_t)ticks;
}

/* The scale and length of an mvhd or mdhd box. */
static void read_header(struct song *s, uint32_t at, uint32_t end, uint32_t *scale, uint32_t *ticks)
{
    const unsigned char *p = end - at >= 20 ? song_peek(s, at, 20) : NULL;
    if (!p) {
        return;
    }
    if (p[0] == 1) {
        p = end - at >= 32 ? song_peek(s, at, 32) : NULL;
        if (p) {
            *scale = be(p + 20, 4);
            *ticks = be(p + 24, 4) ? 0 : be(p + 28, 4);
        }
        return;
    }
    *scale = be(p + 12, 4);
    *ticks = be(p + 16, 4) == UINT32_MAX ? 0 : be(p + 16, 4);
}

static void read_edits(struct movie *m, uint32_t at, uint32_t end)
{
    const unsigned char *p = end - at >= 20 ? song_peek(m->s, at, 20) : NULL;
    if (p && !p[0]) {
        m->now.edits = be(p + 4, 4);
        m->now.edit_ticks = be(p + 8, 4);
        m->now.edit_at = be(p + 12, 4);
    }
}

/* " 00000000 00000840 000001CA 00000000003F31F6": zero, padding in front,
 * padding behind and samples, in hexadecimal. */
static void read_padding(struct movie *m, const char *p)
{
    uint64_t fields[4];
    for (int i = 0; i < 4; i++) {
        uint64_t v = 0;
        uint32_t n = 0;
        while (*p == ' ') {
            p++;
        }
        for (; n < 17 && *p && *p != ' '; p++, n++) {
            int c = *p | 32;
            int digit = *p >= '0' && *p <= '9' ? *p - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) {
                return;
            }
            v = v << 4 | (uint32_t)digit;
        }
        if (!n || n > 16) {
            return;
        }
        fields[i] = v;
    }
    if (fields[1] < 65536 && fields[2] < 65536) {
        m->start = (uint32_t)fields[1];
        m->end = (uint32_t)fields[2];
        m->samples = fields[3];
        m->padded = 1;
    }
}

static const struct {
    uint32_t box;
    uint8_t kind;
} texts[] = {
    {BOX(0xa9, 'n', 'a', 'm'), TAG_TITLE},        {BOX(0xa9, 'A', 'R', 'T'), TAG_ARTIST},
    {BOX(0xa9, 'a', 'l', 'b'), TAG_ALBUM},        {BOX('a', 'A', 'R', 'T'), TAG_ALBUM_ARTIST},
    {BOX(0xa9, 'g', 'e', 'n'), TAG_GENRE},        {BOX(0xa9, 'w', 'r', 't'), TAG_COMPOSER},
    {BOX('s', 'o', 'n', 'm'), TAG_SORT_TITLE},    {BOX('s', 'o', 'a', 'r'), TAG_SORT_ARTIST},
    {BOX('s', 'o', 'a', 'l'), TAG_SORT_ALBUM},    {BOX('s', 'o', 'a', 'a'), TAG_SORT_ALBUM_ARTIST},
    {BOX('s', 'o', 'c', 'o'), TAG_SORT_COMPOSER}, {BOX('t', 'v', 's', 'h'), TAG_SHOW},
    {BOX('t', 'v', 'e', 'n'), TAG_EPISODE},
};

static uint32_t box_text(struct song *s, uint32_t at, uint32_t end, uint32_t kind, char *out, uint32_t size)
{
    uint32_t left = end - at;
    struct stream body = stream_plain(s, at, end);
    stream_text(&body, &left, kind == 2 ? UTF16_BE : UTF8, 0, out, size);
    return out[0] != 0;
}

static void take_value(struct movie *m, uint32_t item, const char *name, uint32_t kind, uint32_t at,
                       uint32_t end)
{
    struct song *s = m->s;
    struct tags *t = s->out;
    uint32_t size = end - at;
    if (item == BOX('c', 'o', 'v', 'r')) {
        take_cover(s, COVER_PLAIN, 3, at, t->cover ? 0 : size, 0);
        return;
    }
    if (item == BOX('-', '-', '-', '-')) {
        if (size <= 4096 && box_text(s, at, end, kind, s->small, 512)) {
            if (same_text(name, "iTunSMPB")) {
                read_padding(m, s->small);
            } else {
                take_named(s, name, s->small);
            }
        }
        return;
    }
    for (unsigned i = 0; i < sizeof texts / sizeof *texts; i++) {
        if (texts[i].box == item) {
            box_text(s, at, end, kind, s->small, 512);
            take_text(s, (enum tag_text)texts[i].kind, s->small);
            return;
        }
    }
    if (item == BOX(0xa9, 'd', 'a', 'y')) {
        box_text(s, at, end, kind, s->small, 512);
        take_year(s, s->small);
        return;
    }
    const unsigned char *p = size && size <= 16 ? song_peek(s, at, size) : NULL;
    if (!p) {
        return;
    }
    uint32_t value = be(p, size < 4 ? size : 4);
    switch (item) {
    case BOX('t', 'r', 'k', 'n'):
    case BOX('d', 'i', 's', 'k'):
        if (size >= 6) {
            uint32_t *number = item == BOX('d', 'i', 's', 'k') ? &t->disc : &t->track;
            uint32_t *total = item == BOX('d', 'i', 's', 'k') ? &t->discs : &t->tracks;
            *number = be(p + 2, 2);
            *total = be(p + 4, 2);
        }
        break;
    case BOX('g', 'n', 'r', 'e'):
        if (value && value <= 148) {
            take_text(s, TAG_GENRE, genres[value - 1]);
        }
        break;
    case BOX('c', 'p', 'i', 'l'):
        t->compilation = value != 0;
        break;
    case BOX('s', 't', 'i', 'k'):
        t->kind = value;
        break;
    case BOX('t', 'v', 's', 'n'):
        t->season = value < 65536 ? value : 0;
        break;
    case BOX('t', 'v', 'e', 's'):
        t->episode = value < 65536 ? value : 0;
        break;
    }
}

static void read_item(struct movie *m, uint32_t item, uint32_t at, uint32_t end)
{
    char name[32] = "";
    while (at < end && end - at >= 16) {
        const unsigned char *p = song_peek(m->s, at, 16);
        uint32_t size = p ? be(p, 4) : 0, kind = p ? be(p + 4, 4) : 0;
        if (size < 8 || size > end - at) {
            return;
        }
        if (kind == BOX('n', 'a', 'm', 'e') && size > 12) {
            box_text(m->s, at + 12, at + size, 1, name, sizeof name);
        } else if (kind == BOX('d', 'a', 't', 'a') && size >= 16) {
            take_value(m, item, name, be(p + 8, 4) & 0xffffff, at + 16, at + size);
        }
        at += size;
    }
}

static void keep_track(struct movie *m)
{
    struct media *kept = m->now.video ? &m->video : &m->audio;
    int any = m->now.audio || m->now.video;
    /* A track that plays goes before one that does not. */
    if (any && ((!kept->audio && !kept->video) || (kept->refused && !m->now.refused))) {
        *kept = m->now;
    }
    memset(&m->now, 0, sizeof m->now);
}

static void walk(struct movie *m, uint32_t at, uint32_t end, uint32_t parent, int depth)
{
    struct song *s = m->s;
    while (at < end && end - at >= 8) {
        const unsigned char *p = song_peek(s, at, 8);
        uint32_t size = p ? be(p, 4) : 0, kind = p ? be(p + 4, 4) : 0, head = 8;
        if (size == 1 && end - at >= 16 && (p = song_peek(s, at, 16)) && !be(p + 8, 4)) {
            size = be(p + 12, 4);
            head = 16;
        } else if (!size && p && !depth) {
            size = end - at;
        }
        if (size < head || size > end - at) {
            return;
        }
        uint32_t body = at + head, stop = at + size;
        if (parent == BOX('i', 'l', 's', 't')) {
            read_item(m, kind, body, stop);
            at = stop;
            continue;
        }
        switch (kind) {
        case BOX('m', 'o', 'o', 'v'):
            m->moov = 1;
            /* fall through */
        case BOX('t', 'r', 'a', 'k'):
        case BOX('m', 'd', 'i', 'a'):
        case BOX('m', 'i', 'n', 'f'):
        case BOX('s', 't', 'b', 'l'):
        case BOX('e', 'd', 't', 's'):
        case BOX('u', 'd', 't', 'a'):
        case BOX('i', 'l', 's', 't'):
            if (depth < 8) {
                walk(m, body, stop, kind, depth + 1);
            }
            if (kind == BOX('t', 'r', 'a', 'k') || kind == BOX('m', 'o', 'o', 'v')) {
                keep_track(m);
            }
            break;
        case BOX('m', 'e', 't', 'a'):
            /* QuickTime leaves out the version in front of the boxes. */
            p = stop - body >= 8 ? song_peek(s, body, 8) : NULL;
            if (p && depth < 8) {
                walk(m, be(p + 4, 4) == BOX('h', 'd', 'l', 'r') ? body : body + 4, stop, kind, depth + 1);
            }
            break;
        case BOX('m', 'v', 'h', 'd'):
            read_header(s, body, stop, &m->scale, &m->ticks);
            break;
        case BOX('m', 'd', 'h', 'd'):
            read_header(s, body, stop, &m->now.scale, &m->now.ticks);
            break;
        case BOX('e', 'l', 's', 't'):
            read_edits(m, body, stop);
            break;
        case BOX('s', 't', 's', 'd'):
            read_samples(m, body, stop);
            break;
        case BOX('s', 't', 't', 's'):
            read_times(m, body, stop);
            break;
        }
        at = stop;
    }
}

static uint32_t milliseconds(uint32_t ticks, uint32_t scale)
{
    uint64_t ms = scale ? (uint64_t)ticks * 1000 / scale : 0;
    return ms > UINT32_MAX - 1 ? 0 : (uint32_t)ms;
}

static void set_audio(struct movie *m, const struct media *a)
{
    struct tags *t = m->s->out;
    uint32_t ticks = a->ticks, scale = a->scale;
    t->rate = a->entry_rate ? a->entry_rate : a->config_rate;
    t->channels = a->channels;
    t->bits = a->bits;
    if (!ticks || !scale) {
        ticks = a->table_ticks;
        scale = scale ? scale : t->rate;
    }
    if (!ticks) {
        ticks = m->ticks;
        scale = m->scale;
    }
    t->duration = milliseconds(ticks, scale);
    int exact = scale == t->rate || scale == a->config_rate;
    if (a->edits == 1 && a->edit_at != UINT32_MAX && a->edit_ticks && m->scale == scale && exact) {
        /* The edit says which part plays. */
        t->samples = a->edit_ticks;
    } else if (exact && a->edits <= 1) {
        t->samples = ticks;
    } else {
        t->samples = (uint64_t)(t->duration + 1) * t->rate / 1000;
    }
    if (m->padded && !a->edits && scale == a->config_rate && m->samples && m->start + m->end < ticks &&
        m->samples == ticks - m->start - m->end) {
        t->start_padding = m->start;
        t->end_padding = m->end;
        t->samples = m->samples;
    }
    if (exact && a->edits <= 1 && t->rate) {
        t->duration = (uint32_t)(t->samples * 1000 / t->rate);
    }
}

enum tags_result read_mp4(struct song *s)
{
    struct tags *t = s->out;
    struct movie m = {.s = s};
    walk(&m, 0, s->in.size, 0, 0);
    if (!m.moov) {
        return refuse(s, TAGS_NO_AUDIO, "no moov box");
    }
    if (m.audio.audio) {
        set_audio(&m, &m.audio);
    }
    if (m.video.video) {
        t->video = 1;
        t->duration = m.ticks ? milliseconds(m.ticks, m.scale) : t->duration;
    } else if (!m.audio.audio) {
        return refuse(s, m.tables ? TAGS_REFUSED : TAGS_NO_AUDIO,
                      m.tables ? "no audio in a format the iPod plays" : "no stsd box");
    }
    if (t->duration) {
        t->bitrate = (uint32_t)((uint64_t)s->in.size * 8 / t->duration);
    }
    const char *why = m.video.video && m.video.refused ? m.video.refused : m.audio.refused;
    return why ? refuse(s, TAGS_REFUSED, why) : TAGS_OK;
}
