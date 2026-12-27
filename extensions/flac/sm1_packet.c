/* SPDX-License-Identifier: GPL-3.0-only */
#include "sm1_packet.h"
#include "sm1_image.h"
#include "rv_libc.h"
#include "flac.inc"

enum { WINDOW = 4096, HEADER = 5, RECORD = 16, REACH = 31 };
static const struct sm1_section sections[] = {
    {0, 0, 0, sizeof init_words / 4, init_lanes},
    {0, 1, 0, sizeof decode_words / 4, decode_lanes},
};
const struct sm1_image flac_sm1_image = {2, sections};

struct source {
    struct flac_info info;
    uint64_t sample, next;
    uint32_t frames, at, size, epoch, payload_at;
    uint8_t assignment, halve, reset, initialized, padded, reuse;
};

static int reserve(struct flac_dma *b, uint32_t size, uint32_t preserve)
{
    if (size <= b->capacity)
        return 1;
    uint32_t capacity = (size + 1023) & ~1023u;
    void *allocation = rv_alloc(flac_self, capacity + 31);
    if (!allocation)
        return 0;
    void *p = (void *)(((uintptr_t)allocation + 31) & ~(uintptr_t)31);
    if (preserve)
        memcpy(p, b->data, preserve);
    rv_free(flac_self, b->allocation);
    b->allocation = allocation;
    b->data = p;
    b->capacity = capacity;
    return 1;
}

int flac_sm1_start(void **state, const struct codec_format *format, const void *framer)
{
    struct source *s = rv_alloc(flac_self, sizeof *s);
    if (!s)
        return -1;
    *s = (struct source){.info = ((const struct flac *)framer)->info,
                         .halve = format->rate > CODEC_RATE_MAX, .reset = 1};
    *state = s;
    return 0;
}

void flac_sm1_reset(void *state, uint64_t start)
{
    (void)start;
    struct source *s = state;
    s->reset = 1;
    s->initialized = s->padded = s->reuse = 0;
    s->at = s->frames = 0;
    ++s->epoch;
}

void flac_sm1_stop(void *state)
{
    struct source *s = state;
    rv_free(flac_self, s);
}

static void word(uint8_t *out, uint32_t value)
{
    out[0] = value >> 8;
    out[1] = value;
}

/* The last native cache chunk may include tags after the frame. Locate its
 * footer by walking field widths, without reconstructing any samples. */
struct bit_cursor {
    const uint8_t *p;
    uint32_t bit, end;
};

static int field(struct bit_cursor *b, unsigned width)
{
    if (width > b->end - b->bit)
        return -1;
    int v = 0;
    while (width--) {
        v = (v << 1) | ((b->p[b->bit / 8] >> (7 - (b->bit & 7))) & 1);
        ++b->bit;
    }
    return v;
}

static int skip(struct bit_cursor *b, uint32_t bits)
{
    if (bits > b->end - b->bit)
        return 0;
    b->bit += bits;
    return 1;
}

static int unary(struct bit_cursor *b)
{
    while (b->bit < b->end) {
        if (!(b->bit & 7) && !b->p[b->bit / 8]) {
            b->bit += 8;
        } else if (field(b, 1)) {
            return 1;
        }
    }
    return 0;
}

static int skip_lane(struct bit_cursor *b, unsigned frames, unsigned width)
{
    int h = field(b, 8);
    if (h < 0 || (h & 128))
        return 0;
    if (h & 1) {
        uint32_t at = b->bit;
        if (!unary(b) || b->bit - at >= width)
            return 0;
        width -= b->bit - at;
    }
    unsigned type = (unsigned)h >> 1;
    if (type <= 1)
        return skip(b, width * (type ? frames : 1));
    if (type < 8 || (type > 12 && type < 32))
        return 0;
    unsigned order = type < 32 ? type - 8 : type - 31;
    if (order > frames || !skip(b, width * order))
        return 0;
    if (type >= 32) {
        int precision = field(b, 4);
        if (precision < 0 || precision == 15 || !skip(b, 5 + (precision + 1) * order))
            return 0;
    }
    int method = field(b, 2), partition = field(b, 4);
    if (method < 0 || method > 1 || partition < 0)
        return 0;
    unsigned count = 1u << partition;
    unsigned block = frames >> partition;
    if (frames % count || block < order)
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned n = block - (i ? 0 : order);
        int k = field(b, 4 + method);
        if (k < 0)
            return 0;
        if (k == (1 << (4 + method)) - 1) {
            k = field(b, 5);
            if (k < 0 || !skip(b, n * k))
                return 0;
        } else {
            while (n--)
                if (!unary(b) || !skip(b, k))
                    return 0;
        }
    }
    return 1;
}

static uint32_t final_extent(const struct source *s, const struct flac_header *h,
                             const uint8_t *p, uint32_t bytes)
{
    struct bit_cursor b = {p, h->bytes * 8, (bytes - 2) * 8};
    for (unsigned ch = 0; ch < s->info.channels; ++ch) {
        unsigned side = s->assignment == 9 ? !ch : (s->assignment >= 8 && ch);
        if (!skip_lane(&b, h->blocksize, s->info.bps + side))
            return 0;
    }
    return (b.bit + 7) / 8 + 2;
}

/* Copy from Apple's cache directly into the DMA record before release.
 * Header-only drains leave the compressed bytes in place. */
static int load(struct source *s, const struct codec_packet_source *input, uint32_t used)
{
    uint32_t epoch = s->epoch;
    const uint8_t *p;
    uint32_t bytes;
    while (input->fetch(input->context, &p, &bytes)) {
        struct flac_header h;
        if (!flac_parse_header(&s->info, p, bytes, &h) || bytes < h.bytes + 2 ||
            h.sample >= s->info.samples) {
            input->release(input->context);
            continue;
        }
        s->sample = h.sample;
        s->frames = h.blocksize;
        s->at = 0;
        s->assignment = p[3] >> 4;
        if (h.sample + h.blocksize >= s->info.samples)
            bytes = final_extent(s, &h, p, bytes);
        s->size = bytes && !flac_crc16(p, bytes) ? bytes - h.bytes - 2 : 0;
        if (epoch != s->epoch)
            used = HEADER;
        s->payload_at = used + RECORD;
        if (s->size > CODEC_CHUNK_MAX ||
            !reserve(flac_dma, s->payload_at + s->size, used == HEADER ? 0 : used)) {
            input->release(input->context);
            return -1;
        }
        if (s->size)
            memcpy(flac_dma->data + s->payload_at, p + h.bytes, s->size);
        input->release(input->context);
        return 1;
    }
    return 0;
}

int flac_sm1_packet(void *state, const struct codec_packet_source *input, uint8_t **data,
                    uint32_t *bytes, uint64_t *first, uint32_t *frames)
{
    struct source *s = state;
    uint32_t used = HEADER, records = 0, epoch = s->epoch;
    unsigned step = 1 + s->halve;
    for (;;) {
        if (s->at == s->frames) {
            if (s->padded)
                return 0;
            if (s->initialized && s->sample + s->frames >= s->info.samples) {
                if (!s->halve)
                    return 0;
                s->sample = s->info.samples;
                s->frames = REACH;
                s->at = s->size = 0;
                s->padded = 1;
            } else {
                int got = load(s, input, used);
                if (got <= 0)
                    return got;
                if (epoch != s->epoch) {
                    epoch = s->epoch;
                    records = 0;
                    used = HEADER;
                }
            }
        }
        if (!s->initialized) {
            s->next = (*input->target + step - 1) / step;
            if (s->next * step < s->sample)
                s->next = (s->sample + step - 1) / step;
            s->initialized = 1;
        }
        uint64_t start = s->sample + s->at;
        uint64_t wanted = s->next * step;
        uint64_t lead = wanted;
        if (s->halve)
            lead = wanted > REACH ? wanted - REACH : 0;
        uint32_t remain = s->frames - s->at;
        /* Decode the complete 16-bit window into Y, then drain from CENTRE
         * just like a later slot. Keep skipping whole preroll frames. */
        int slice = !s->halve && s->info.bps <= 16 && lead < start + remain;
        if (start < lead && s->reset && !slice) {
            uint32_t skip = lead - start > remain ? remain : (uint32_t)(lead - start);
            s->at += skip;
            continue;
        }

        uint32_t length = remain > WINDOW ? WINDOW : remain;
        if (!s->padded && start + length > s->info.samples)
            length = (uint32_t)(s->info.samples - start);
        uint64_t output_end = start + length;
        if (s->halve)
            output_end = output_end > REACH ? (output_end - REACH + 1) / 2 : 0;
        uint32_t count = output_end > s->next ? (uint32_t)(output_end - s->next) : 0;
        /* A small MeCCA output slot can drain a single decoded window across
         * multiple arms. Only its first packet needs the compressed frame. */
        int drained = count <= input->limit;
        if (!drained)
            count = input->limit;
        uint32_t payload = s->reuse ? 0 : s->size;
        /* Only zero-output preroll records precede the record that publishes
         * PCM. A seek may put the filter history in the preceding frame. */
        if (!length || records >= 255 ||
            (s->padded && !reserve(flac_dma, used + RECORD, used)))
            return -1;
        /* A later window of a multi-window frame no longer needs preroll. */
        if (payload && s->payload_at != used + RECORD) {
            memmove(flac_dma->data + used + RECORD, flac_dma->data + s->payload_at,
                    payload);
            s->payload_at = used + RECORD;
        }
        uint8_t *r = flac_dma->data + used;
        word(r, s->frames);
        r[2] = s->info.bps;
        r[3] = s->assignment;
        word(r + 4, s->at);
        word(r + 6, length);
        word(r + 8, count ? (uint32_t)(wanted - start) : 0);
        word(r + 10, count);
        r[12] = s->halve | (s->reset << 1) | (s->reuse << 2) | (drained << 3);
        r[13] = payload >> 16;
        word(r + 14, payload);
        used += RECORD + payload;
        ++records;
        s->reuse = !drained;
        if (drained) {
            s->at += length;
            if (!s->padded && start + length == s->info.samples)
                s->at = s->frames;
        }
        s->reset = 0;
        if (!count)
            continue;
        uint8_t *p = flac_dma->data;
        word(p, input->seed);
        word(p + 2, input->seed >> 16);
        p[4] = records;
        *data = p;
        *bytes = used;
        *first = s->next;
        *frames = count;
        s->next += count;
        return 0;
    }
}

int flac_sm1_supports(const struct codec_format *format)
{
#ifndef FLAC_SM1_FULL_WINDOW
    /* On Classic, full windows at both 44.1 and 48 kHz can stall before first PCM. */
    if (format && format->chunk_frames_max == WINDOW)
        return 0;
#endif
    if (!format || format->rate > 48000 || !format->chunk_frames_max ||
        format->chunk_frames_max > WINDOW)
        return 0;
#ifdef FLAC_SM1_MONO24
    if (format->channels == 1 && format->bits <= 24)
        return 1;
#endif
    return format->channels <= 2 && format->bits <= 16;
}

const struct codec_sm1_decoder flac_sm1 = {&flac_sm1_image, flac_sm1_packet, flac_sm1_supports};
