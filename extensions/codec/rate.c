/* SPDX-License-Identifier: GPL-3.0-only */

/* Sources above 48 kHz are halved. Output n of a stage is the filter centred
 * on its input 2n, with silence before the first input and after the last.
 * A stage keeps its inputs in one linear buffer that starts HALVE_REACH
 * inputs before the next output's centre and filters RATE_CHUNK outputs at a
 * time. A seek starts the decoder rate_lead frames before the target, so the
 * filter holds real input by the time the target comes out and the output
 * matches straight playback.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/convert.c
 * (fca3a74) by morgenman. */

#include "halve.h"
#include "rate.h"
#include "rv_api.h"
#include "rv_libc.h"

enum { BUFFER = HALVE_SPAN + 2 * RATE_CHUNK };

struct halver {
    int32_t buffer[CODEC_PLANES][BUFFER];
    int32_t out[CODEC_PLANES][RATE_CHUNK];
    uint32_t length;           /* inputs buffered */
    uint64_t taken, made;      /* inputs taken and outputs made */
};

extern rv_extension_handle codec_self;

int rate_stages(uint32_t rate)
{
    int stages = 0;
    while (rate > CODEC_RATE_MAX) {
        rate /= 2;
        if (++stages > RATE_STAGES_MAX)
            return -1;
    }
    return stages;
}

uint64_t rate_frames(uint8_t stages, uint64_t frames)
{
    for (int i = 0; i < stages; i++)
        frames = (frames + 1) / 2;
    return frames;
}

uint32_t rate_lead(uint8_t stages)
{
    return stages ? 2u * (HALVE_REACH + 1) << stages : 0;
}

static void clear(struct halver *h)
{
    memset(h->buffer, 0, sizeof h->buffer);
    h->length = HALVE_REACH;
    h->taken = h->made = 0;
}

int rate_init(struct rate *rate, uint8_t channels, uint8_t stages)
{
    *rate = (struct rate){channels, stages, {0}, {0}, 0, 0, 0};
    for (int i = 0; i < stages; i++) {
        rate->stage[i] = rv_alloc(codec_self, sizeof(struct halver));
        if (!rate->stage[i])
            return -1;
        clear(rate->stage[i]);
    }
    return 0;
}

void rate_free(struct rate *rate)
{
    for (int i = 0; i < RATE_STAGES_MAX; i++) {
        rv_free(codec_self, rate->stage[i]);
        rate->stage[i] = 0;
    }
    rate->stages = 0;
    rate->in_left = 0;
    rate->ended = 0;
}

void rate_reset(struct rate *rate)
{
    for (int i = 0; i < rate->stages; i++)
        clear(rate->stage[i]);
    rate->in_left = 0;
    rate->ended = 0;
}

void rate_feed(struct rate *rate, int32_t *const *planes, uint32_t frames)
{
    for (uint32_t c = 0; c < rate->channels; c++)
        rate->in[c] = planes[c];
    rate->in_at = 0;
    rate->in_left = frames;
}

void rate_end(struct rate *rate)
{
    rate->ended = 1;
}

uint32_t rate_take(struct rate *rate, int32_t **planes)
{
    uint32_t channels = rate->channels;
    if (!rate->stages) {
        uint32_t frames = rate->in_left;
        if (!frames)
            return 0;
        for (uint32_t c = 0; c < channels; c++)
            planes[c] = rate->in[c] + rate->in_at;
        rate->in_at += frames;
        rate->in_left = 0;
        return frames;
    }
    struct halver *h = rate->stage[0];
    /* Once the history and the next window both lie in the same decoder
     * plane, filter it there. Keep its tail for a subsequent split window. */
    uint32_t step = 2 * RATE_CHUNK;
    if (h->length == HALVE_SPAN && rate->in_at >= HALVE_SPAN && rate->in_left >= step) {
        for (uint32_t c = 0; c < channels; c++) {
            const int32_t *window = rate->in[c] + rate->in_at - HALVE_SPAN;
            halve_block(window, h->out[c], RATE_CHUNK);
            memcpy(h->buffer[c], window + step, HALVE_SPAN * sizeof *window);
            planes[c] = h->out[c];
        }
        rate->in_at += step;
        rate->in_left -= step;
        h->taken += step;
        h->made += RATE_CHUNK;
        return RATE_CHUNK;
    }
    /* Fill the buffer from the fed block, or with silence at the end. */
    while (h->length < BUFFER) {
        uint32_t take = BUFFER - h->length;
        if (rate->in_left) {
            if (take > rate->in_left)
                take = rate->in_left;
            for (uint32_t c = 0; c < channels; c++)
                memcpy(&h->buffer[c][h->length], rate->in[c] + rate->in_at, take * sizeof(int32_t));
            rate->in_at += take;
            rate->in_left -= take;
            h->taken += take;
        } else if (rate->ended) {
            for (uint32_t c = 0; c < channels; c++)
                memset(&h->buffer[c][h->length], 0, take * sizeof(int32_t));
        } else {
            break;
        }
        h->length += take;
    }
    /* Every output whose window is complete; at the end, as many as the
     * inputs make, (taken + 1) / 2 in all. */
    uint32_t count = h->length > HALVE_SPAN ? (h->length - HALVE_SPAN) / 2 : 0;
    if (count > RATE_CHUNK)
        count = RATE_CHUNK;
    if (rate->ended && !rate->in_left) {
        uint64_t total = (h->taken + 1) / 2;
        if (count > total - h->made)
            count = (uint32_t)(total - h->made);
    } else if (h->length < BUFFER) {
        return 0; /* more input first, so that every take is a whole chunk */
    }
    if (!count)
        return 0;
    for (uint32_t c = 0; c < channels; c++) {
        halve_block(h->buffer[c], h->out[c], count);
        memmove(h->buffer[c], h->buffer[c] + 2 * count, (h->length - 2 * count) * sizeof(int32_t));
        planes[c] = h->out[c];
    }
    h->length -= 2 * count;
    h->made += count;
    return count;
}
