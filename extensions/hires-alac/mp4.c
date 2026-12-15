/* SPDX-License-Identifier: GPL-3.0-only */

/* Reads the first sound track of an MP4 file: moov > trak > mdia (hdlr,
 * mdhd, minf > stbl). The sample table gives each packet's length (stsz),
 * duration (stts) and place: packets are grouped into chunks (stsc), and
 * each chunk has a file offset (stco or co64). Chunks that follow one
 * another without a gap form one run, so a file with only its audio in mdat
 * keeps one offset. The framer streams the file in order, so a chunk that
 * starts before the end of the previous one leaves the file to Apple. */

#include "mp4.h"
#include <string.h>

#define TAG(a, b, c, d)                                                                      \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

enum { BOX_HEADER = 8, LARGE_HEADER = 16, STTS_MAX = 4096 };

struct box {
    uint64_t body, end;
    uint32_t type;
};

static uint32_t be16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t be64(const uint8_t *p)
{
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

static int read_at(const struct mp4_io *io, uint64_t offset, void *buffer, uint32_t bytes)
{
    return io->read(io->context, offset, buffer, bytes) == bytes;
}

/* The box at `at`, which has to end by `limit`. A size of 0 runs to limit. */
static int box_at(const struct mp4_io *io, uint64_t at, uint64_t limit, struct box *box)
{
    uint8_t header[LARGE_HEADER];
    if (at > limit || limit - at < BOX_HEADER || !read_at(io, at, header, BOX_HEADER))
        return 0;
    uint64_t size = be32(header);
    box->type = be32(header + 4);
    box->body = at + BOX_HEADER;
    if (size == 1) {
        if (limit - at < LARGE_HEADER || !read_at(io, at + BOX_HEADER, header + BOX_HEADER, 8))
            return 0;
        size = be64(header + BOX_HEADER);
        box->body = at + LARGE_HEADER;
    } else if (size == 0) {
        size = limit - at;
    }
    if (size < box->body - at || size > limit - at)
        return 0;
    box->end = at + size;
    return 1;
}

/* The first box of `type` among the boxes in [from, limit). */
static int find_box(const struct mp4_io *io, uint64_t from, uint64_t limit, uint32_t type,
                    struct box *found)
{
    struct box box;
    for (uint64_t at = from; box_at(io, at, limit, &box); at = box.end) {
        if (box.type == type) {
            *found = box;
            return 1;
        }
    }
    return 0;
}

static int find_child(const struct mp4_io *io, const struct box *parent, uint32_t type,
                      struct box *found)
{
    return find_box(io, parent->body, parent->end, type, found);
}

/* Reads fixed-size table entries in order through a small buffer. */
struct reader {
    const struct mp4_io *io;
    uint64_t at, end;
    uint32_t pos, len;
    uint8_t buffer[192];
};

static void reader_init(struct reader *r, const struct mp4_io *io, uint64_t at, uint64_t end)
{
    r->io = io;
    r->at = at;
    r->end = end;
    r->pos = r->len = 0;
}

static const uint8_t *reader_get(struct reader *r, uint32_t bytes)
{
    if (r->len - r->pos < bytes) {
        uint32_t keep = r->len - r->pos;
        memmove(r->buffer, r->buffer + r->pos, keep);
        uint32_t want = (uint32_t)sizeof r->buffer - keep;
        if (want > r->end - r->at)
            want = (uint32_t)(r->end - r->at);
        if (want && !read_at(r->io, r->at, r->buffer + keep, want))
            return 0;
        r->at += want;
        r->pos = 0;
        r->len = keep + want;
        if (r->len < bytes)
            return 0;
    }
    const uint8_t *entry = r->buffer + r->pos;
    r->pos += bytes;
    return entry;
}

/* The boxes of the sound track's sample table. */
struct track {
    struct box stsd, stts, stsc, stsz, stco;
    int wide; /* co64 */
    uint32_t timescale;
};

static enum mp4_result find_track(const struct mp4_io *io, const struct box *moov,
                                  struct track *t)
{
    struct box trak, mdia, hdlr, mdhd, minf, stbl;
    uint8_t bytes[24];
    for (uint64_t at = moov->body; box_at(io, at, moov->end, &trak); at = trak.end) {
        if (trak.type != TAG('t', 'r', 'a', 'k'))
            continue;
        if (!find_child(io, &trak, TAG('m', 'd', 'i', 'a'), &mdia) ||
            !find_child(io, &mdia, TAG('h', 'd', 'l', 'r'), &hdlr) ||
            hdlr.end - hdlr.body < 12 || !read_at(io, hdlr.body, bytes, 12))
            continue;
        if (be32(bytes + 8) != TAG('s', 'o', 'u', 'n'))
            continue;
        /* The first sound track is the one Apple plays. */
        if (!find_child(io, &mdia, TAG('m', 'd', 'h', 'd'), &mdhd) ||
            mdhd.end - mdhd.body < 24 || !read_at(io, mdhd.body, bytes, 24))
            return MP4_INVALID;
        t->timescale = be32(bytes + (bytes[0] == 1 ? 20 : 12));
        if (!find_child(io, &mdia, TAG('m', 'i', 'n', 'f'), &minf) ||
            !find_child(io, &minf, TAG('s', 't', 'b', 'l'), &stbl) ||
            !find_child(io, &stbl, TAG('s', 't', 's', 'd'), &t->stsd))
            return MP4_INVALID;
        if (!find_child(io, &stbl, TAG('s', 't', 's', 'z'), &t->stsz))
            return MP4_OTHER; /* stz2, which ALAC encoders do not write */
        if (!find_child(io, &stbl, TAG('s', 't', 't', 's'), &t->stts) ||
            !find_child(io, &stbl, TAG('s', 't', 's', 'c'), &t->stsc))
            return MP4_INVALID;
        t->wide = !find_child(io, &stbl, TAG('s', 't', 'c', 'o'), &t->stco);
        if (t->wide && !find_child(io, &stbl, TAG('c', 'o', '6', '4'), &t->stco))
            return MP4_INVALID;
        return MP4_ALAC;
    }
    return MP4_OTHER;
}

/* The ALACSpecificConfig of the first sample description. Its alac box
 * follows the audio sample entry fields of the entry's version, inside a
 * QuickTime wave box in some files. */
static enum mp4_result read_config(struct mp4 *mp4, const struct mp4_io *io,
                                   const struct box *stsd)
{
    static const uint32_t sound_fields[3] = {20, 36, 56};
    uint8_t bytes[8];
    struct box entry, alac, wave;
    if (stsd->end - stsd->body < 8 || !read_at(io, stsd->body, bytes, 8) || !be32(bytes + 4) ||
        !box_at(io, stsd->body + 8, stsd->end, &entry))
        return MP4_INVALID;
    if (entry.type != TAG('a', 'l', 'a', 'c'))
        return MP4_OTHER;
    if (entry.end - entry.body < 10 || !read_at(io, entry.body + 8, bytes, 2))
        return MP4_INVALID;
    uint32_t version = be16(bytes);
    if (version > 2)
        return MP4_OTHER;
    uint64_t fields = entry.body + 8 + sound_fields[version];
    if (!find_box(io, fields, entry.end, TAG('a', 'l', 'a', 'c'), &alac) &&
        !(find_box(io, fields, entry.end, TAG('w', 'a', 'v', 'e'), &wave) &&
          find_child(io, &wave, TAG('a', 'l', 'a', 'c'), &alac)))
        return MP4_INVALID;
    const uint8_t *c = mp4->config;
    if (alac.end - alac.body < 4 + MP4_CONFIG_BYTES ||
        !read_at(io, alac.body + 4, mp4->config, MP4_CONFIG_BYTES))
        return MP4_INVALID;
    mp4->frame_length = be32(c);
    mp4->bits = c[5];
    mp4->channels = c[9];
    mp4->rate = be32(c + 20);
    /* compatibleVersion 0; the bit depths and channels the decoder writes;
     * the rice limit it accepts (alac_decode_frame). */
    if (c[4] != 0 || (mp4->bits != 16 && mp4->bits != 24) || mp4->channels < 1 ||
        mp4->channels > 2 || !mp4->frame_length || mp4->frame_length > MP4_FRAMES_MAX ||
        c[8] < 1 || c[8] > 25 || !mp4->rate)
        return MP4_OTHER;
    return MP4_ALAC;
}

static enum mp4_result read_sizes(struct mp4 *mp4, const struct mp4_io *io,
                                  const struct box *stsz)
{
    uint8_t bytes[12];
    if (stsz->end - stsz->body < 12 || !read_at(io, stsz->body, bytes, 12))
        return MP4_INVALID;
    uint32_t fixed = be32(bytes + 4);
    mp4->packets = be32(bytes + 8);
    if (!mp4->packets)
        return MP4_INVALID;
    if (mp4->packets > MP4_PACKETS_MAX)
        return MP4_OTHER;
    if (!fixed && stsz->end - stsz->body - 12 < (uint64_t)mp4->packets * 4)
        return MP4_INVALID;
    mp4->sizes = io->alloc(io->context, mp4->packets * (uint32_t)sizeof *mp4->sizes);
    if (!mp4->sizes)
        return MP4_NO_MEMORY;
    struct reader r;
    reader_init(&r, io, stsz->body + 12, stsz->end);
    for (uint32_t i = 0; i < mp4->packets; i++) {
        uint32_t size = fixed;
        if (!fixed) {
            const uint8_t *entry = reader_get(&r, 4);
            if (!entry)
                return MP4_INVALID;
            size = be32(entry);
        }
        if (!size)
            return MP4_INVALID;
        if (size > UINT16_MAX)
            return MP4_OTHER;
        mp4->sizes[i] = (uint16_t)size;
        if (size > mp4->largest)
            mp4->largest = size;
    }
    return MP4_ALAC;
}

static enum mp4_result read_times(struct mp4 *mp4, const struct mp4_io *io,
                                  const struct box *stts)
{
    uint8_t bytes[8];
    if (stts->end - stts->body < 8 || !read_at(io, stts->body, bytes, 8))
        return MP4_INVALID;
    uint32_t count = be32(bytes + 4);
    if (!count || stts->end - stts->body - 8 < (uint64_t)count * 8)
        return MP4_INVALID;
    if (count > STTS_MAX)
        return MP4_OTHER;
    mp4->times = io->alloc(io->context, count * (uint32_t)sizeof *mp4->times);
    if (!mp4->times)
        return MP4_NO_MEMORY;
    struct reader r;
    reader_init(&r, io, stts->body + 8, stts->end);
    uint32_t packets = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = reader_get(&r, 8);
        if (!entry)
            return MP4_INVALID;
        uint32_t n = be32(entry), delta = be32(entry + 4);
        if (!n)
            continue;
        if (!delta || delta > mp4->frame_length || n > mp4->packets - packets)
            return MP4_INVALID;
        mp4->times[mp4->time_count++] = (struct mp4_time){n, delta};
        packets += n;
        mp4->frames += (uint64_t)n * delta;
    }
    return packets == mp4->packets ? MP4_ALAC : MP4_INVALID;
}

/* Walks the chunks and counts the runs, writing them when `runs` is set. */
static enum mp4_result walk_chunks(const struct mp4 *mp4, const struct mp4_io *io,
                                   const struct track *t, struct mp4_run *runs,
                                   uint32_t *count)
{
    uint8_t bytes[8];
    uint32_t width = t->wide ? 8 : 4;
    if (t->stsc.end - t->stsc.body < 8 || !read_at(io, t->stsc.body, bytes, 8))
        return MP4_INVALID;
    uint32_t entries = be32(bytes + 4);
    if (!entries || t->stsc.end - t->stsc.body - 8 < (uint64_t)entries * 12)
        return MP4_INVALID;
    if (t->stco.end - t->stco.body < 8 || !read_at(io, t->stco.body, bytes, 8))
        return MP4_INVALID;
    uint32_t chunks = be32(bytes + 4);
    if (t->stco.end - t->stco.body - 8 < (uint64_t)chunks * width)
        return MP4_INVALID;

    struct reader stsc, stco;
    reader_init(&stsc, io, t->stsc.body + 8, t->stsc.end);
    reader_init(&stco, io, t->stco.body + 8, t->stco.end);
    const uint8_t *entry = reader_get(&stsc, 12);
    if (!entry || be32(entry) != 1)
        return MP4_INVALID;
    uint32_t per_chunk = be32(entry + 4), next_first = 0;
    if (--entries) {
        if (!(entry = reader_get(&stsc, 12)))
            return MP4_INVALID;
        next_first = be32(entry);
        if (next_first < 1)
            return MP4_INVALID;
    }

    uint32_t packet = 0, found = 0;
    uint64_t expected = 0;
    for (uint32_t chunk = 1; chunk <= chunks; chunk++) {
        while (next_first && chunk == next_first) {
            per_chunk = be32(entry + 4);
            next_first = 0;
            if (--entries) {
                if (!(entry = reader_get(&stsc, 12)))
                    return MP4_INVALID;
                next_first = be32(entry);
                if (next_first <= chunk)
                    return MP4_INVALID;
            }
        }
        const uint8_t *place = reader_get(&stco, width);
        if (!place)
            return MP4_INVALID;
        uint64_t offset = t->wide ? be64(place) : be32(place);
        if (!per_chunk || per_chunk > mp4->packets - packet)
            return MP4_INVALID;
        if (!packet || offset != expected) {
            if (packet && offset < expected)
                return MP4_OTHER;
            if (runs)
                runs[found] = (struct mp4_run){offset, packet};
            found++;
        }
        uint64_t bytes_in_chunk = 0;
        for (uint32_t i = 0; i < per_chunk; i++)
            bytes_in_chunk += mp4->sizes[packet + i];
        if (offset > io->size || bytes_in_chunk > io->size - offset)
            return MP4_INVALID;
        expected = offset + bytes_in_chunk;
        packet += per_chunk;
    }
    if (packet != mp4->packets)
        return MP4_INVALID;
    *count = found;
    return MP4_ALAC;
}

static enum mp4_result read_runs(struct mp4 *mp4, const struct mp4_io *io,
                                 const struct track *t)
{
    uint32_t count;
    enum mp4_result result = walk_chunks(mp4, io, t, 0, &count);
    if (result != MP4_ALAC)
        return result;
    mp4->runs = io->alloc(io->context, count * (uint32_t)sizeof *mp4->runs);
    if (!mp4->runs)
        return MP4_NO_MEMORY;
    mp4->run_count = count;
    return walk_chunks(mp4, io, t, mp4->runs, &count);
}

/* ---- the cursor ---- */

/* The run that holds `packet`: the last run that starts at or before it. */
static uint32_t run_of(const struct mp4 *mp4, uint32_t packet)
{
    uint32_t low = 0, high = mp4->run_count;
    while (high - low > 1) {
        uint32_t middle = low + (high - low) / 2;
        if (mp4->runs[middle].packet <= packet)
            low = middle;
        else
            high = middle;
    }
    return low;
}

/* Puts the cursor on `packet`, from 0 to mp4->packets (the end). */
static void cursor_at(struct mp4 *mp4, uint32_t packet)
{
    struct mp4_cursor *c = &mp4->cursor;
    c->packet = packet;
    c->run = run_of(mp4, packet);
    c->offset = mp4->runs[c->run].offset;
    for (uint32_t p = mp4->runs[c->run].packet; p < packet; p++)
        c->offset += mp4->sizes[p];
    c->frame = 0;
    c->time = 0;
    c->time_left = 0;
    uint32_t left = packet;
    while (c->time < mp4->time_count && left >= mp4->times[c->time].count) {
        c->frame += (uint64_t)mp4->times[c->time].count * mp4->times[c->time].delta;
        left -= mp4->times[c->time].count;
        c->time++;
    }
    if (c->time < mp4->time_count) {
        c->frame += (uint64_t)left * mp4->times[c->time].delta;
        c->time_left = mp4->times[c->time].count - left;
    }
}

static void cursor_advance(struct mp4 *mp4)
{
    struct mp4_cursor *c = &mp4->cursor;
    c->offset += mp4->sizes[c->packet];
    c->frame += mp4->times[c->time].delta;
    c->packet++;
    if (!--c->time_left && ++c->time < mp4->time_count)
        c->time_left = mp4->times[c->time].count;
    if (c->run + 1 < mp4->run_count && mp4->runs[c->run + 1].packet == c->packet) {
        c->run++;
        c->offset = mp4->runs[c->run].offset;
    }
}

/* Puts the cursor on the first packet that starts at or after `offset`. */
static void relocate(struct mp4 *mp4, uint64_t offset)
{
    uint32_t low = 0, high = mp4->run_count;
    while (high - low > 1) {
        uint32_t middle = low + (high - low) / 2;
        if (mp4->runs[middle].offset <= offset)
            low = middle;
        else
            high = middle;
    }
    uint32_t packet = mp4->runs[low].packet;
    uint32_t end = low + 1 < mp4->run_count ? mp4->runs[low + 1].packet : mp4->packets;
    uint64_t at = mp4->runs[low].offset;
    while (packet < end && at < offset)
        at += mp4->sizes[packet++];
    cursor_at(mp4, packet);
}

/* ---- the interface ---- */

void mp4_close(struct mp4 *mp4, const struct mp4_io *io)
{
    if (mp4->sizes)
        io->free(io->context, mp4->sizes);
    if (mp4->times)
        io->free(io->context, mp4->times);
    if (mp4->runs)
        io->free(io->context, mp4->runs);
    mp4->sizes = 0;
    mp4->times = 0;
    mp4->runs = 0;
}

enum mp4_result mp4_open(struct mp4 *mp4, const struct mp4_io *io,
                         int (*accept)(const struct mp4 *mp4))
{
    memset(mp4, 0, sizeof *mp4);
    struct box moov;
    struct track track;
    if (!find_box(io, 0, io->size, TAG('m', 'o', 'o', 'v'), &moov))
        return MP4_OTHER;
    enum mp4_result result = find_track(io, &moov, &track);
    if (result == MP4_ALAC)
        result = read_config(mp4, io, &track.stsd);
    if (result != MP4_ALAC)
        return result;
    /* stts counts in the track's timescale, which ALAC encoders set to the
     * sample rate. */
    if (track.timescale != mp4->rate || (accept && !accept(mp4)))
        return MP4_OTHER;
    result = read_sizes(mp4, io, &track.stsz);
    if (result == MP4_ALAC)
        result = read_times(mp4, io, &track.stts);
    if (result == MP4_ALAC)
        result = read_runs(mp4, io, &track);
    if (result != MP4_ALAC) {
        mp4_close(mp4, io);
        return result;
    }
    cursor_at(mp4, 0);
    return MP4_ALAC;
}

int mp4_next(struct mp4 *mp4, uint32_t bytes, uint64_t offset, uint32_t *start,
             uint32_t *length, uint32_t *consumed, uint64_t *frame, uint32_t *frames)
{
    struct mp4_cursor *c = &mp4->cursor;
    *start = 0;
    if (offset > c->offset && c->packet < mp4->packets)
        relocate(mp4, offset);
    if (c->packet >= mp4->packets) {
        *consumed = bytes; /* after the last packet: the rest of the file */
        return 0;
    }
    if (offset < c->offset) {
        uint64_t gap = c->offset - offset;
        *consumed = gap < bytes ? (uint32_t)gap : bytes;
        return 0;
    }
    uint32_t size = mp4->sizes[c->packet];
    if (bytes < size) {
        *consumed = 0;
        return 0;
    }
    *length = *consumed = size;
    *frame = c->frame;
    *frames = mp4->times[c->time].delta;
    cursor_advance(mp4);
    return 1;
}

void mp4_seek(struct mp4 *mp4, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    uint32_t packet = 0;
    uint64_t at = 0;
    for (uint32_t t = 0; t < mp4->time_count; t++) {
        uint64_t span = (uint64_t)mp4->times[t].count * mp4->times[t].delta;
        if (frame < at + span) {
            packet += (uint32_t)((frame - at) / mp4->times[t].delta);
            break;
        }
        at += span;
        packet += mp4->times[t].count;
    }
    if (packet >= mp4->packets)
        packet = mp4->packets - 1;
    cursor_at(mp4, packet);
    *offset = mp4->cursor.offset;
    *start = mp4->cursor.frame;
}
