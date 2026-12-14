/* SPDX-License-Identifier: GPL-3.0-only */

/* FLAC streams for the decoder in libffmpegFLAC. The framer finds a frame's
 * end at the next header: one that passes its CRC-8, matches STREAMINFO and
 * follows the frame in sample number, which a sync pattern inside frame
 * data all but never does. The decoder checks each frame's CRC-16 and mutes
 * a frame that fails it, as libFLAC does. A seek brackets the
 * target with the SEEKTABLE's points, then probes the file where the sample
 * numbers found so far put the target, and walks the last frames by their
 * headers, each checked by its CRC-8. The frame header rules follow the
 * FLAC format specification (RFC 9639).
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/flac_source.c
 * (fca3a74) by morgenman. */

#include "flac.h"
#include <string.h>

enum {
    STREAMINFO = 0,
    SEEKTABLE = 3,
    STREAMINFO_BYTES = 34,
    ID3_BYTES = 10, /* an ID3v2 header, and its footer */
    SEEKPOINT_BYTES = 18,
    HEADER_BYTES_MAX = 16,    /* a frame header with every optional field */
    FRAME_LARGEST = 1 << 17,  /* the longest frame taken when STREAMINFO gives no maximum */
    SCAN_BYTES = 4096,        /* a seek reads the file in windows of this size */
    BISECT_WINDOW = 65536,    /* probe until the target is this close, then walk */
    PROBES_MAX = 32,          /* probes of one seek, with a bisection after each poor one */
    TAIL_BYTES = 1 << 17,     /* searched for the last frame */
};

static uint32_t be(const uint8_t *at, int bytes)
{
    uint32_t value = 0;
    while (bytes--)
        value = value << 8 | *at++;
    return value;
}

static uint8_t crc8(const uint8_t *at, uint32_t bytes)
{
    uint8_t crc = 0;
    while (bytes--) {
        crc ^= *at++;
        for (int bit = 0; bit < 8; bit++)
            crc = (uint8_t)(crc & 0x80 ? crc << 1 ^ 0x07 : crc << 1);
    }
    return crc;
}

/* The index of the first 0xff byte in at[0..bytes), or bytes: a word at a
 * time once aligned, as frame data holds few of them. */
static uint32_t find_ff(const uint8_t *at, uint32_t bytes)
{
    typedef uint32_t __attribute__((may_alias)) word_t;
    uint32_t i = 0;
    while (i < bytes && ((uintptr_t)(at + i) & 3))
        if (at[i++] == 0xff)
            return i - 1;
    for (; i + 4 <= bytes; i += 4) {
        uint32_t word = ~*(const word_t *)(at + i); /* a 0xff byte is a zero byte */
        if ((word - 0x01010101u) & ~word & 0x80808080u)
            break;
    }
    while (i < bytes && at[i] != 0xff)
        i++;
    return i;
}

/* The frame header at `at`, `bytes` long at most. Returns 1 with its first
 * sample, block size and length for a valid header of this stream, else 0. */
int flac_parse_header(const struct flac_info *info, const uint8_t *at, uint32_t bytes,
                        struct flac_header *out)
{
    static const uint16_t blocksizes[16] = {0,    192,  576,  1152, 2304,  4608,  0,     0,
                                            256,  512,  1024, 2048, 4096,  8192,  16384, 32768};
    static const uint8_t sizes[8] = {0, 8, 12, 0, 16, 20, 24, 32};
    if (bytes > HEADER_BYTES_MAX)
        bytes = HEADER_BYTES_MAX;
    if (bytes < 6 || at[0] != 0xff || (at[1] & 0xfe) != 0xf8)
        return 0;
    uint32_t code = at[2] >> 4, rate = at[2] & 15;
    uint32_t channels = at[3] >> 4, size = at[3] >> 1 & 7;
    if (!code || rate == 15 || channels > 10 || size == 3 || at[3] & 1)
        return 0;
    uint32_t i = 4, extra;
    uint64_t number = at[i++];
    if (number & 0x80) {
        if ((number & 0xc0) == 0x80 || number == 0xff)
            return 0;
        for (extra = 0; number & (0x40 >> extra); extra++)
            ;
        number &= 0x3f >> extra;
        while (extra--) {
            if (i >= bytes || (at[i] & 0xc0) != 0x80)
                return 0;
            number = number << 6 | (at[i++] & 0x3f);
        }
    }
    uint32_t blocksize = blocksizes[code];
    if (code == 6 || code == 7) {
        uint32_t width = code - 5;
        if (i + width > bytes)
            return 0;
        blocksize = be(at + i, (int)width) + 1;
        i += width;
    }
    i += rate == 12 ? 1 : rate >= 13 ? 2 : 0;
    if (i >= bytes || crc8(at, i) != at[i])
        return 0;
    /* The channels and sample size must be the stream's, so a false sync in
     * audio data rarely passes. */
    if (blocksize > info->max_blocksize || (channels < 8 ? channels + 1 : 2) != info->channels ||
        (size && sizes[size] != info->bps))
        return 0;
    if (!(at[1] & 1) && info->min_blocksize == info->max_blocksize)
        number *= info->max_blocksize;
    out->sample = number;
    out->blocksize = blocksize;
    out->bytes = i + 1;
    return 1;
}

/* ---- the framer ---- */

/* Frame headers in the file from `offset` on and before `limit`, window by
 * window: with `first`, the first one; else the last one whose sample is at
 * or before `until`, up to the first one past it. 1 with the header's offset
 * in *at. A run of short frames, as silence makes, has many headers in one
 * window. */
static int find_header(struct flac *flac, uint64_t offset, uint64_t limit, int first,
                       uint64_t until, uint64_t *at, struct flac_header *out)
{
    uint8_t window[SCAN_BYTES];
    struct flac_header header;
    int found = 0;
    while (offset < limit) {
        uint32_t got = flac->io.read(flac->io.context, offset, window, SCAN_BYTES);
        if (got < 6)
            return found;
        for (uint32_t i = 0; i + 6 <= got && offset + i < limit;) {
            if (window[i] == 0xff && (window[i + 1] & 0xfe) == 0xf8 &&
                flac_parse_header(&flac->info, window + i, got - i, &header) &&
                header.sample + header.blocksize <= flac->info.samples) {
                if (!first && header.sample > until)
                    return found;
                *at = offset + i;
                *out = header;
                found = 1;
                if (first)
                    return 1;
                i += header.bytes;
            } else {
                i++;
            }
        }
        if (got < SCAN_BYTES)
            return found;
        offset += got - HEADER_BYTES_MAX;
    }
    return found;
}

/* The stream's length from its last frame, for a STREAMINFO that leaves it 0. */
static uint64_t length_from_end(struct flac *flac)
{
    struct flac_header last = {0, 0, 0};
    uint64_t at, from = flac->io.size > TAIL_BYTES ? flac->io.size - TAIL_BYTES : 0;
    if (from < flac->info.first_frame)
        from = flac->info.first_frame;
    flac->info.samples = UINT64_MAX; /* any sample number passes while searching */
    find_header(flac, from, flac->io.size, 0, UINT64_MAX - 1, &at, &last);
    return last.sample + last.blocksize;
}

/* The length of the ID3v2 tag at the file's start, 0 without one. */
static uint32_t id3_length(const struct flac_io *io)
{
    uint8_t tag[ID3_BYTES];
    if (io->read(io->context, 0, tag, ID3_BYTES) != ID3_BYTES || memcmp(tag, "ID3", 3) ||
        tag[3] == 0xff || tag[4] == 0xff || (tag[6] | tag[7] | tag[8] | tag[9]) & 0x80)
        return 0;
    uint32_t size = (uint32_t)tag[6] << 21 | tag[7] << 14 | tag[8] << 7 | tag[9];
    return ID3_BYTES + size + (tag[5] & 0x10 ? ID3_BYTES : 0);
}

/* The metadata: STREAMINFO into *f and the offset of the first frame. 0 when
 * the file is a FLAC stream within the extension's limits. The stream may
 * follow an ID3v2 tag. */
static int read_info(const struct flac_io *io, struct flac_info *f)
{
    uint8_t head[4 + STREAMINFO_BYTES];
    uint64_t marker = id3_length(io), offset = marker + 4;
    int seen = 0;
    memset(f, 0, sizeof *f);
    if (io->read(io->context, marker, head, 4) != 4 || memcmp(head, "fLaC", 4))
        return FLAC_UNPLAYABLE;
    for (;;) {
        if (io->read(io->context, offset, head, 4) != 4)
            return FLAC_UNPLAYABLE;
        uint32_t type = head[0] & 0x7f, bytes = be(head + 1, 3);
        if (type == STREAMINFO) {
            if (offset != marker + 4 || bytes < STREAMINFO_BYTES ||
                io->read(io->context, offset + 4, head + 4, STREAMINFO_BYTES) != STREAMINFO_BYTES)
                return FLAC_UNPLAYABLE;
            const uint8_t *info = head + 4;
            f->min_blocksize = (uint16_t)be(info, 2);
            f->max_blocksize = (uint16_t)be(info + 2, 2);
            f->min_framesize = be(info + 4, 3);
            f->max_framesize = be(info + 7, 3);
            f->rate = be(info + 10, 3) >> 4;
            f->channels = (uint8_t)((info[12] >> 1 & 7) + 1);
            f->bps = (uint8_t)(((info[12] & 1) << 4 | info[13] >> 4) + 1);
            f->samples = (uint64_t)(info[13] & 15) << 32 | be(info + 14, 4);
            seen = 1;
        } else if (type == SEEKTABLE && !f->seektable) {
            f->seektable = offset + 4;
            f->seekpoints = bytes / SEEKPOINT_BYTES;
        }
        offset += 4 + bytes;
        if (head[0] & 0x80)
            break;
    }
    if (!seen || f->max_blocksize < 16 || f->max_blocksize > FLAC_BLOCK_MAX ||
        f->channels > FLAC_CHANNELS_MAX || f->bps < 4 || f->bps > 32 || !f->rate ||
        f->max_framesize > FRAME_LARGEST || offset >= io->size)
        return FLAC_UNPLAYABLE;
    /* The framer starts its scan for the next header at the shortest frame
     * size, so a size the longest frame contradicts counts as unknown. */
    if (f->max_framesize && f->min_framesize > f->max_framesize)
        f->min_framesize = 0;
    f->first_frame = offset;
    return 0;
}

int flac_open(struct flac *flac, const struct flac_io *io)
{
    memset(flac, 0, sizeof *flac);
    flac->io = *io;
    struct flac_info *f = &flac->info;
    if (read_info(io, f))
        return FLAC_UNPLAYABLE;
    if (!f->samples)
        f->samples = length_from_end(flac);
    return f->samples && f->samples != UINT64_MAX ? 0 : FLAC_UNPLAYABLE;
}

/* Drops bytes before the next sync pattern when data[0] holds no header:
 * without one, a tail that may hold the start of a header stays, or at the
 * file's end everything goes. */
static void resync(uint8_t *data, uint32_t bytes, int at_end, struct codec_chunk *out)
{
    uint32_t i = 1;
    while (i + 1 < bytes) {
        i += find_ff(data + i, bytes - 1 - i);
        if (i + 1 < bytes && (data[i + 1] & 0xfe) == 0xf8)
            break;
        i++;
    }
    if (i + 1 < bytes)
        out->consumed = i;
    else if (at_end)
        out->consumed = bytes;
    else
        out->consumed = bytes > HEADER_BYTES_MAX ? bytes - HEADER_BYTES_MAX : 0;
}

/* Sets the scan on the frame whose header is at `offset`: the next header
 * lies past this one and the CRC-16, and no nearer than the shortest frame. */
static void scan_from(struct flac *flac, uint64_t offset, const struct flac_header *header)
{
    flac->scan.offset = offset;
    flac->scan.header = *header;
    flac->scan.known = 1;
    flac->scan.at = header->bytes + 2;
    if (flac->scan.at < flac->info.min_framesize)
        flac->scan.at = flac->info.min_framesize;
}

/* The frame under `header`, the first `bytes` at hand, as the chunk. */
static int frame_out(const struct flac_header *header, uint32_t bytes, struct codec_chunk *out)
{
    out->start = 0;
    out->bytes = out->consumed = bytes;
    out->frame = header->sample;
    out->frames = header->blocksize;
    return 1;
}

int flac_next(struct flac *flac, uint8_t *data, uint32_t bytes, uint64_t offset,
              struct codec_chunk *out)
{
    const struct flac_info *info = &flac->info;
    /* The metadata is dropped: the decoder reads it at start. */
    if (offset < info->first_frame) {
        uint64_t left = info->first_frame - offset;
        out->consumed = left < bytes ? (uint32_t)left : bytes;
        return 0;
    }
    int at_end = offset + bytes >= flac->io.size;
    if (!flac->scan.known || flac->scan.offset != offset) {
        if (!flac_parse_header(info, data, bytes, &flac->scan.header)) {
            resync(data, bytes, at_end, out);
            return 0;
        }
        scan_from(flac, offset, &flac->scan.header);
    }
    const struct flac_header *first = &flac->scan.header;
    uint32_t longest = info->max_framesize ? info->max_framesize + HEADER_BYTES_MAX : FRAME_LARGEST;
    uint64_t want = first->sample + first->blocksize;
    /* The stream's last frame has no header after it: it ends at the file's
     * end or after the longest frame, whichever comes first. The decoder
     * stops at its CRC-16, so a trailing tag does no harm. */
    if (want == info->samples) {
        if (bytes < longest && !at_end) {
            out->consumed = 0;
            return 0;
        }
        flac->scan.known = 0;
        return frame_out(first, bytes < longest ? bytes : longest, out);
    }
    uint32_t i = flac->scan.at;
    while (i + 1 < bytes) {
        i += find_ff(data + i, bytes - 1 - i);
        if (i + 1 >= bytes)
            break;
        if ((data[i + 1] & 0xfe) == 0xf8) {
            struct flac_header next;
            if (bytes - i < HEADER_BYTES_MAX && !at_end)
                break; /* the candidate may run past the bytes at hand */
            if (flac_parse_header(info, data + i, bytes - i, &next) && next.sample == want) {
                frame_out(first, i, out);
                scan_from(flac, offset + i, &next); /* the next call starts here */
                return 1;
            }
        }
        if (i > longest)
            break;
        i++;
    }
    if (i > longest) {
        out->consumed = 1; /* a false sync at the start */
        flac->scan.known = 0;
        return 0;
    }
    if (at_end) {
        /* A frame that no header follows before the file's end, as in a
         * file cut short, runs to the end. */
        flac->scan.known = 0;
        return frame_out(first, bytes, out);
    }
    flac->scan.at = i;
    out->consumed = 0;
    return 0;
}

/* The point `index` of the SEEKTABLE: 1 with its sample, the file offset of
 * its frame and the frame's length; 0 for a placeholder or a read failure. */
static int seek_point(const struct flac *flac, uint32_t index, uint64_t *sample, uint64_t *at,
                      uint32_t *blocksize)
{
    uint8_t point[SEEKPOINT_BYTES];
    if (flac->io.read(flac->io.context, flac->info.seektable + (uint64_t)index * SEEKPOINT_BYTES,
                      point, SEEKPOINT_BYTES) != SEEKPOINT_BYTES)
        return 0;
    *sample = (uint64_t)be(point, 4) << 32 | be(point + 4, 4);
    *at = flac->info.first_frame + ((uint64_t)be(point + 8, 4) << 32 | be(point + 12, 4));
    *blocksize = be(point + 16, 2);
    return *sample != UINT64_MAX && *blocksize && *at < flac->io.size;
}

/* The frame at or before `frame`: *offset is its file offset and *start its
 * first sample. The first frame holds any target below the smallest block;
 * then the SEEKTABLE's two points around the target, the last placed by a
 * binary search over the table, bound the file range. Inside the range each
 * probe lands where the samples found so far put the target, as frames of
 * one stream are near one size; a probe next to the target leaves most of
 * the range, so only two poor probes in a row bring one in the middle, and a
 * stream whose frame sizes vary converges all the same. The last frames up
 * to the target are walked by their headers. */
int flac_seek(struct flac *flac, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    const struct flac_info *info = &flac->info;
    struct flac_header header;
    uint64_t at, best_at = info->first_frame, best_sample = 0;
    uint64_t low = info->first_frame, high = flac->io.size, low_sample = 0,
             high_sample = info->samples;
    uint32_t blocksize;
    if (frame >= info->samples)
        frame = info->samples - 1;
    if (frame < info->min_blocksize)
        goto done;
    if (info->seekpoints) {
        uint32_t lo = 0, hi = info->seekpoints;
        uint64_t sample, point_at;
        /* The first point past the target, if any, bounds the range above. */
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (!seek_point(flac, mid, &sample, &point_at, &blocksize)) {
                hi = mid; /* placeholders sit at the table's end */
                continue;
            }
            if (sample > frame) {
                hi = mid;
                high = point_at;
                high_sample = sample;
            } else {
                lo = mid + 1;
                low = best_at = point_at;
                low_sample = best_sample = sample;
                if (frame < sample + blocksize)
                    goto done;
            }
        }
    }
    /* Window: two of the longest frames, so the walk sees at most a few. */
    uint64_t window = info->max_framesize ? 2u * info->max_framesize + HEADER_BYTES_MAX
                                          : BISECT_WINDOW;
    int poor = 0; /* probes in a row that left more than half of the range */
    for (int probes = 0; probes < PROBES_MAX && high - low > window; probes++) {
        uint64_t guess, span = high - low;
        if (poor > 1 || high_sample <= low_sample) {
            guess = low + span / 2;
        } else {
            /* The target's place in the range, in 1/65536, in 32-bit arithmetic. */
            uint64_t num = frame - low_sample, den = high_sample - low_sample;
            uint32_t drop = 0;
            while (den >> drop > 0xffff)
                drop++;
            uint64_t ratio = ((uint32_t)(num >> drop) << 16) / (uint32_t)(den >> drop);
            guess = low + (ratio * span >> 16);
            /* Off the ends a miss still halves nothing; keep a margin. */
            if (guess < low + window / 2)
                guess = low + window / 2;
            else if (guess > high - window / 2)
                guess = high - window / 2;
        }
        if (!find_header(flac, guess, high, 1, 0, &at, &header)) {
            high = guess; /* no frame starts from the guess on: the target's is below it */
        } else if (header.sample > frame) {
            high = at;
            high_sample = header.sample;
        } else {
            low = best_at = at;
            low_sample = best_sample = header.sample;
            if (frame < header.sample + header.blocksize)
                goto done;
        }
        poor = high - low > span / 2 ? poor + 1 : 0;
    }
    if (find_header(flac, low, high, 0, frame, &at, &header)) {
        best_at = at;
        best_sample = header.sample;
    }
done:
    *offset = best_at;
    *start = best_sample;
    return 0;
}

/* ---- host reference decoder ---- */
#ifndef FLAC_SM1_PLAYER
static void quiet(void)
{
}

int flac_decoder_init(struct flac_decoder *d, const struct flac_info *info,
                      void *(*alloc)(void *context, uint32_t bytes), void *context)
{
    FLACContext *c = &d->context;
    memset(d, 0, sizeof *d);
    d->info = *info;
    c->min_blocksize = info->min_blocksize;
    c->max_blocksize = info->max_blocksize;
    c->samplerate = (int)info->rate;
    c->channels = info->channels;
    c->bps = c->stream_bps = info->bps;
    c->output_depth = flac_output_depth(info);
    for (int i = 0; i < 2; i++) {
        c->decoded[i] = alloc(context, (uint32_t)info->max_blocksize * sizeof(int32_t));
        if (!c->decoded[i])
            return FLAC_NO_MEMORY;
    }
    if (info->bps == 32 && info->channels == 2) {
        c->side = alloc(context, (uint32_t)info->max_blocksize * sizeof(int64_t));
        if (!c->side)
            return FLAC_NO_MEMORY;
    }
    return 0;
}

int flac_decode(struct flac_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes)
{
    FLACContext *c = &d->context;
    struct flac_header header;
    if (!flac_parse_header(&d->info, chunk, bytes, &header))
        return -1;
    /* A frame whose body the decoder cannot read, or whose CRC-16 over
     * everything before it fails, comes out as silence of its length: the
     * stream keeps its timing. */
    int damaged = flac_decode_frame(c, (uint8_t *)chunk, (int)bytes, quiet) ||
                  (uint32_t)c->framesize > bytes;
    if (!damaged) {
        uint32_t frame_bytes = (uint32_t)c->framesize - 2;
        damaged = flac_crc16(chunk, frame_bytes) != be(chunk + frame_bytes, 2);
    }
    if (damaged)
        for (int i = 0; i < 2; i++)
            memset(c->decoded[i], 0, header.blocksize * sizeof(int32_t));
    planes[0] = c->decoded[0];
    planes[1] = c->decoded[1];
    return (int)header.blocksize;
}

#endif
