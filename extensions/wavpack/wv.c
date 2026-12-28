/* SPDX-License-Identifier: GPL-3.0-only */

/* WavPack streams for the decoder in libwavpack. A file is a run of blocks,
 * each with a 32-byte header that gives its first sample and length,
 * followed by metadata items and the bitstream among them. The framer hands
 * each block to the decoder whole; the decoder opens libwavpack's bitstream
 * over the block's own bytes and unpacks it a slice at a time. A seek
 * bisects the file on block headers. */

#include "wv.h"
#include <string.h>

enum {
    SCAN_BYTES = 4096,
    BISECT_WINDOW = 1 << 17, /* probe until the target is this close, then walk */
    PROBES_MAX = 32,         /* probes of one seek, with a bisection after each poor one */
    TAIL_BYTES = 1 << 21,  /* searched for the last block: a block and a tag with art */
    BLOCK_MAX = 1 << 20,   /* ckSize of a well-formed block stays below it */
    VERSION_MIN = MIN_STREAM_VERS,
    VERSION_MAX = MAX_STREAM_VERS,
    SRATE_CUSTOM = 15,     /* the rate is in an ID_SAMPLE_RATE item */
};

/* The header rates, by the SRATE field. */
static const uint32_t rates[15] = {6000,  8000,  9600,  11025, 12000, 16000, 22050, 24000,
                                   32000, 44100, 48000, 64000, 88200, 96000, 192000};

struct header {
    uint32_t size;    /* the block's bytes, header included */
    uint32_t total, index, samples, flags;
};

struct item {
    uint8_t id;
    uint32_t bytes;  /* of data, an odd length exact */
    uint32_t stored; /* bytes the item takes in the block after its id and length */
};

static uint32_t le32(const uint8_t *at)
{
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* 1 when `h` starts a block header, with its fields in *out. */
static int parse_header(const uint8_t *h, struct header *out)
{
    uint32_t size = le32(h + 4), version = (uint32_t)h[8] | (uint32_t)h[9] << 8;
    if (h[0] != 'w' || h[1] != 'v' || h[2] != 'p' || h[3] != 'k' || size & 1 ||
        size < WV_HEADER_BYTES - 8 || size >= BLOCK_MAX || version < VERSION_MIN ||
        version > VERSION_MAX)
        return 0;
    out->size = size + 8;
    out->total = le32(h + 12);
    out->index = le32(h + 16);
    out->samples = le32(h + 20);
    out->flags = le32(h + 24);
    return 1;
}

/* The metadata item at `at`, from its first `bytes` bytes; 1 with *out and
 * the item's data at `at` + the returned header length, else 0. */
static int parse_item(const uint8_t *at, uint32_t bytes, struct item *out, uint32_t *head)
{
    if (bytes < 2)
        return 0;
    uint32_t id = at[0], length = (uint32_t)at[1] << 1;
    *head = 2;
    if (id & ID_LARGE) {
        if (bytes < 4)
            return 0;
        length += (uint32_t)at[2] << 9 | (uint32_t)at[3] << 17;
        *head = 4;
    }
    if (id & ID_ODD_SIZE && !length)
        return 0;
    out->stored = length;
    out->bytes = id & ID_ODD_SIZE ? length - 1 : length;
    out->id = (uint8_t)(id & ~(ID_LARGE | ID_ODD_SIZE));
    return 1;
}

/* ---- the framer ---- */

/* The first header of a block with samples, starting a frame, at or after
 * `offset` and before `limit`; 1 with its offset in *at. */
static int find_block(struct wv *wv, uint64_t offset, uint64_t limit, uint64_t *at,
                      struct header *out)
{
    uint8_t window[SCAN_BYTES];
    while (offset < limit) {
        uint32_t got = wv->io.read(wv->io.context, offset, window, SCAN_BYTES);
        if (got < WV_HEADER_BYTES)
            return 0;
        for (uint32_t i = 0; i + WV_HEADER_BYTES <= got && offset + i < limit; i++) {
            if (window[i] != 'w')
                continue;
            if (parse_header(window + i, out) && out->samples && out->flags & INITIAL_BLOCK) {
                *at = offset + i;
                return 1;
            }
        }
        if (got < SCAN_BYTES)
            return 0;
        offset += got - WV_HEADER_BYTES + 1;
    }
    return 0;
}

/* What the first block's header and metadata say. */
static int read_first(struct wv *wv)
{
    uint8_t head[WV_HEADER_BYTES], data[8];
    struct header h;
    struct item item;
    uint64_t at;
    uint32_t used, length;
    if (!find_block(wv, 0, wv->io.size, &at, &h))
        return WV_UNPLAYABLE;
    if (h.flags & UNKNOWN_FLAGS || !(h.flags & FINAL_BLOCK))
        return WV_UNPLAYABLE; /* a multichannel frame of several blocks */
    wv->first = at;
    wv->first_index = h.index;
    wv->first_bytes = h.size;
    wv->block_samples = h.samples < WV_SLICE ? WV_SLICE : h.samples;
    wv->first_samples = h.samples;
    wv->samples = h.total;
    wv->channels = h.flags & MONO_FLAG ? 1 : 2;
    wv->bits = (uint8_t)(((h.flags & BYTES_STORED) + 1) * 8 - ((h.flags & SHIFT_MASK) >> SHIFT_LSB));
    uint32_t srate = (h.flags & SRATE_MASK) >> SRATE_LSB;
    wv->rate = srate == SRATE_CUSTOM ? 0 : rates[srate];
    wv->terms = 0;
    /* The items before the bitstream: terms, channels and a custom rate. */
    for (used = WV_HEADER_BYTES; used < h.size; used += length + item.stored) {
        uint32_t got = wv->io.read(wv->io.context, at + used, head, 4);
        if (!parse_item(head, got, &item, &length) || used + length + item.stored > h.size)
            return WV_UNPLAYABLE;
        if (item.id == ID_WV_BITSTREAM)
            break;
        if (item.id == ID_DECORR_TERMS) {
            wv->terms = (uint8_t)(item.bytes > MAX_NTERMS ? MAX_NTERMS : item.bytes);
            continue;
        }
        if (item.id != ID_CHANNEL_INFO && item.id != ID_SAMPLE_RATE)
            continue;
        if (item.bytes > sizeof data ||
            wv->io.read(wv->io.context, at + used + length, data, item.bytes) != item.bytes)
            return WV_UNPLAYABLE;
        if (item.id == ID_CHANNEL_INFO) {
            if (!item.bytes || data[0] != wv->channels)
                return WV_UNPLAYABLE;
        } else if (item.bytes == 3)
            wv->rate = (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16;
    }
    return 0;
}

int wv_open(struct wv *wv, const struct wv_io *io)
{
    memset(wv, 0, sizeof *wv);
    wv->io = *io;
    if (read_first(wv))
        return WV_UNPLAYABLE;
    if (wv->samples == UINT32_MAX) {
        /* No length in the header: the last block tells it. */
        struct header h;
        uint64_t at, from = wv->io.size > TAIL_BYTES ? wv->io.size - TAIL_BYTES : 0;
        wv->samples = 0;
        while (find_block(wv, from, wv->io.size, &at, &h)) {
            wv->samples = (uint64_t)h.index + h.samples;
            from = at + h.size;
        }
    }
    return wv->samples && wv->rate ? 0 : WV_UNPLAYABLE;
}

int wv_next(struct wv *wv, uint8_t *data, uint32_t bytes, uint64_t offset,
            struct codec_chunk *out)
{
    int at_end = offset + bytes >= wv->io.size;
    struct header h;
    if (wv->skip) {
        out->consumed = wv->skip < bytes ? wv->skip : bytes;
        wv->skip -= out->consumed;
        return 0;
    }
    if (bytes < WV_HEADER_BYTES) {
        out->consumed = at_end ? bytes : 0;
        return 0;
    }
    if (!parse_header(data, &h)) {
        /* Drop up to the next header. Without one, keep a tail that may hold
         * the start of a header, or drop everything at the file's end. */
        uint32_t i = 1;
        while (i + WV_HEADER_BYTES <= bytes && !(data[i] == 'w' && parse_header(data + i, &h)))
            i++;
        if (i + WV_HEADER_BYTES <= bytes)
            out->consumed = i;
        else if (at_end)
            out->consumed = bytes;
        else
            out->consumed = bytes - WV_HEADER_BYTES + 1;
        return 0;
    }
    if (h.size > CODEC_CHUNK_MAX) {
        /* Larger than a chunk can be: dropped, over as many calls as it takes. */
        out->consumed = h.size < bytes ? h.size : bytes;
        wv->skip = h.size - out->consumed;
        return 0;
    }
    if (h.size > bytes) {
        out->consumed = at_end ? bytes : 0; /* a truncated last block is dropped */
        return 0;
    }
    if (!h.samples || !(h.flags & INITIAL_BLOCK)) {
        out->consumed = h.size;
        return 0;
    }
    out->start = 0;
    out->bytes = out->consumed = h.size;
    out->frame = h.index;
    out->frames = h.samples;
    return 1;
}

/* The block at or before `frame`: the first block holds any target inside
 * it; else each probe lands where the sample indices found so far put the
 * target, as the blocks of a stream are near one size, and only two poor
 * probes in a row bring one in the middle. The last blocks up to the target
 * are walked by their headers. */
int wv_seek(struct wv *wv, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    struct header h;
    uint64_t at, best_at = wv->first, best_index = wv->first_index;
    uint64_t low = wv->first, high = wv->io.size, low_index = wv->first_index,
             high_index = wv->samples;
    wv->skip = 0; /* the reads start over at the block found */
    if (frame >= wv->samples)
        frame = wv->samples - 1;
    if (frame < wv->first_index + wv->first_samples)
        goto done;
    int poor = 0; /* probes in a row that left more than half of the range */
    for (int probes = 0; probes < PROBES_MAX && high - low > BISECT_WINDOW; probes++) {
        uint64_t guess, span = high - low;
        if (poor > 1 || high_index <= low_index) {
            guess = low + span / 2;
        } else {
            /* The target's place in the range, in 1/65536, in 32-bit arithmetic. */
            uint64_t num = frame - low_index, den = high_index - low_index;
            uint32_t drop = 0;
            while (den >> drop > 0xffff)
                drop++;
            uint64_t ratio = ((uint32_t)(num >> drop) << 16) / (uint32_t)(den >> drop);
            guess = low + (ratio * span >> 16);
            if (guess < low + BISECT_WINDOW / 2)
                guess = low + BISECT_WINDOW / 2;
            else if (guess > high - BISECT_WINDOW / 2)
                guess = high - BISECT_WINDOW / 2;
        }
        if (!find_block(wv, guess, high, &at, &h)) {
            high = guess; /* no block starts from the guess on: the target's is below it */
        } else if (h.index > frame) {
            high = at;
            high_index = h.index;
        } else {
            low = best_at = at;
            low_index = best_index = h.index;
            if (frame < (uint64_t)h.index + h.samples)
                goto done;
        }
        poor = high - low > span / 2 ? poor + 1 : 0;
    }
    /* The last block that starts at or before the frame. */
    for (at = low; find_block(wv, at, high, &at, &h) && h.index <= frame; at += h.size) {
        best_at = at;
        best_index = h.index;
    }
done:
    *offset = best_at;
    *start = best_index;
    return 0;
}

/* ---- the decoder ---- */

/* Blocks of a stream are alike in size; the copy grows in steps so that a
 * slightly larger one does not reallocate. */
enum { BLOCK_ROOM_STEP = 16384 };

static int block_room(struct wv_decoder *d, uint32_t bytes)
{
    if (bytes <= d->capacity)
        return 0;
    uint32_t capacity = (bytes + BLOCK_ROOM_STEP - 1) / BLOCK_ROOM_STEP * BLOCK_ROOM_STEP;
    uint8_t *block = d->alloc(d->alloc_context, capacity);
    if (!block)
        return -1;
    if (d->block)
        d->free(d->alloc_context, d->block);
    d->block = block;
    d->capacity = capacity;
    return 0;
}

int wv_decoder_init(struct wv_decoder *d, const struct wv *wv,
                    void *(*alloc)(void *context, uint32_t bytes),
                    void (*free)(void *context, void *memory), void *context)
{
    memset(d, 0, sizeof *d);
    d->channels = wv->channels;
    d->context.total_samples = (uint32_t)-1;
    d->alloc = alloc;
    d->free = free;
    d->alloc_context = context;
    return block_room(d, wv->first_bytes + 1);
}

void wv_decoder_free(struct wv_decoder *d)
{
    if (d->block)
        d->free(d->alloc_context, d->block);
    d->block = 0;
    d->capacity = 0;
}

/* Sets libwavpack up on a block, as its unpack_init does from a file: the
 * header, then each metadata item up to the bitstream, which opens over the
 * block's own bytes. */
static int open_block(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes)
{
    WavpackStream *wps = &d->context.stream;
    struct header h;
    if (bytes < WV_HEADER_BYTES || !parse_header(chunk, &h) || h.size > bytes ||
        h.flags & UNKNOWN_FLAGS)
        return -1;
    memcpy(&wps->wphdr, chunk, sizeof wps->wphdr);
    little_endian_to_native(&wps->wphdr, WavpackHeaderFormat);
    wps->sample_index = h.index;
    wps->mute_error = FALSE;
    wps->crc = 0xffffffff;
    CLEAR(wps->wvbits);
    CLEAR(wps->decorr_passes);
    CLEAR(wps->w);
    for (uint32_t used = WV_HEADER_BYTES; used < h.size;) {
        struct item item;
        uint32_t head;
        if (!parse_item(chunk + used, h.size - used, &item, &head) ||
            used + head + item.stored > h.size)
            return -1;
        /* get_words peeks a whole byte at each sample, so at a block's last
         * sample it reads one byte past the bitstream. The stream is opened
         * one byte long for that: the byte is the next item's or the copy's
         * zero pad, and its bits are never used. */
        WavpackMetadata meta = {
            .byte_length = (int32_t)(item.id == ID_WV_BITSTREAM ? item.stored + 1 : item.bytes),
            .data = (void *)(chunk + used + head),
            .id = item.id,
        };
        if (!process_metadata(&d->context, &meta))
            return -1;
        if (item.id == ID_WV_BITSTREAM)
            break;
        used += head + item.stored;
    }
    if (!bs_is_open(&wps->wvbits))
        return -1;
    d->left = h.samples;
    return 0;
}

/* Copies a chunk's block, with a zero byte after it, and sets the decoder
 * up on the copy. */
static int take_block(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes)
{
    struct header h;
    d->left = 0;
    if (bytes < WV_HEADER_BYTES || !parse_header(chunk, &h) || h.size > bytes ||
        block_room(d, h.size + 1))
        return -1;
    memcpy(d->block, chunk, h.size);
    d->block[h.size] = 0;
    return open_block(d, d->block, h.size);
}

static int decode_slice(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes, int *more)
{
    WavpackStream *wps = &d->context.stream;
    if (chunk ? take_block(d, chunk, bytes) : !d->left)
        return -1;
    uint32_t want = d->left < WV_SLICE ? d->left : WV_SLICE;
    uint32_t got = (uint32_t)unpack_samples(&d->context, d->interleaved, want);
    if (!got) {
        d->left = 0;
        return -1;
    }
    if (wps->wvbits.error && !wps->mute_error) {
        /* The bitstream ran out before the block's samples: the rest of the
         * block is silence, as libwavpack mutes a block that fails. */
        memset(d->interleaved, 0, sizeof d->interleaved);
        wps->mute_error = TRUE;
    }
    d->left -= got;
    *more = d->left > 0;
    return (int)got;
}

int wv_decode_interleaved(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes,
                          const int32_t **pcm, int *more)
{
    int got = decode_slice(d, chunk, bytes, more);
    if (got > 0)
        *pcm = d->interleaved;
    return got;
}

static inline int32_t pcm16(int32_t x)
{
    /* Include rounding in the range test so the signed addition stays in range. */
    if ((uint32_t)x + (1u << 28) + 4096 >= (1u << 29))
        return 32767 ^ (x >> 31);
    return (x + 4096) >> 13;
}

int wv_decode_pcm16(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes,
                    const int16_t **pcm, int *more)
{
    int got = decode_slice(d, chunk, bytes, more);
    if (got <= 0)
        return got;
    for (int i = 0; i < got * d->channels; ++i)
        d->packed[i] = pcm16(d->interleaved[i]);
    *pcm = d->packed;
    return got;
}

int wv_decode(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
              int *more)
{
    int got = decode_slice(d, chunk, bytes, more);
    if (got <= 0)
        return got;
    if (d->channels == 1) {
        planes[0] = planes[1] = d->interleaved;
        return (int)got;
    }
    wv_split_stereo(d->interleaved, d->right, got);
    planes[0] = d->interleaved;
    planes[1] = d->right;
    return (int)got;
}

void wv_reset(struct wv_decoder *d)
{
    d->left = 0;
}
