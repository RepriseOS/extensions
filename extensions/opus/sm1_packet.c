/* SPDX-License-Identifier: GPL-3.0-only */
#include "oggopus.h"
#include "sm1_image.h"
#include "rv_libc.h"
#include "opus.inc"

static const struct sm1_section sections[] = {
    {0, 0, 0, sizeof init_words / 4, init_lanes},
    {0, 1, 0, sizeof decode_words / 4, decode_lanes},
};
static const struct sm1_image image = {2, sections};

enum { MAX_FRAMES = 960 };

/* The guest may still be reading the last transfer after decoder teardown. */
static uint8_t dma[16 + MAX_FRAMES * 8] __attribute__((aligned(32)));

static int packet(void *state, const struct codec_packet_source *src, uint8_t **data,
                  uint32_t *bytes, uint64_t *first, uint32_t *frames)
{
    struct oggopus_decoder *d = state;
    while (d->at < d->total) {
        if (!d->pending) {
            const uint8_t *chunk = 0;
            uint32_t size = 0;
            int fetch = !d->more;
            if (fetch && !src->fetch(src->context, &chunk, &size))
                return -1;
            int more = 0;
            int got = oggopus_decode(d, chunk, size, &d->samples, &more);
            if (fetch)
                src->release(src->context);
            d->more = more && got > 0;
            if (got <= 0)
                continue;
            d->pending = (uint32_t)got;
            d->used = 0;
        }
        if (d->at < *src->target) {
            uint64_t skip = *src->target - d->at;
            uint32_t n = skip < d->pending ? (uint32_t)skip : d->pending;
            d->pending -= n;
            d->used += n;
            d->at += n;
            continue;
        }
        uint32_t n = src->limit < MAX_FRAMES ? src->limit : MAX_FRAMES;
        if (n > d->pending)
            n = d->pending;
        if (n > d->total - d->at)
            n = (uint32_t)(d->total - d->at);
        if (!n)
            return -1;
        dma[0] = (uint8_t)(n >> 7);
        dma[1] = (uint8_t)(n << 1);
        dma[3] = 0;
        if (!d->samples) {
            dma[2] = opus_sm1_mode() + (d->channels == 1 ? 2 : 0);
            uint32_t header = 4 + 4 * d->channels;
            for (unsigned c = 0; c < d->channels; ++c) {
                const int32_t *x = d->synthesis[c];
                uint32_t skip = d->trim + d->used;
                int32_t seed = opus_sm1_history(x, skip, d->history[c]);
                memcpy(dma + 4 + 4 * c, &seed, 4);
                memcpy(dma + header + 4 * c * n, x + skip, 4 * n);
            }
            *bytes = header + 4 * n * d->channels;
            if (d->apply_gain) {
                dma[3] = 1;
                memcpy(dma + *bytes, &d->gain, 4);
                *bytes += 4;
            }
        } else {
            dma[2] = d->channels == 1 ? 33 : 32;
            *bytes = 4 + 2 * n * d->channels;
            memcpy(dma + 4, d->samples + d->used * d->channels, *bytes - 4);
        }
        *data = dma;
        *first = d->at;
        *frames = n;
        d->at += n;
        d->used += n;
        d->pending -= n;
        return 0;
    }
    return -1;
}

const struct codec_sm1_decoder opus_sm1 = {&image, packet, 0};
