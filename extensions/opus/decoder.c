/* SPDX-License-Identifier: GPL-3.0-only */

/* The decoder module: the framer and the decoder of the codec library's Ogg Opus
 * streams. */

#include "codec_module.h"
#include "oggopus.h"
#include "opus.h"
#include "rv_api.h"
#include "rv_libc.h"

static rv_extension_handle self;
static int packed;

/* libopus's allocator, which its config.h names. */
void *_ogg_malloc(size_t bytes)
{
    return rv_alloc(self, bytes);
}

void _ogg_free(void *block)
{
    rv_free(self, block);
}

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

static enum codec_open_result open(struct codec_stream *stream,
                                   struct codec_format *format, void **state)
{
    struct oggopus *opus = rv_alloc(self, sizeof *opus);
    if (!opus)
        return CODEC_OPEN_APPLE;
    struct ogg_io io = {read_file, stream, codec_file_size(stream)};
    int status = oggopus_open(opus, &io);
    if (status) {
        rv_free(self, opus);
        if (status == OGGOPUS_NOT_OPUS)
            return CODEC_OPEN_APPLE;
        if (status == OGGOPUS_GRANULE)
            return CODEC_OPEN_RETRY;
        return CODEC_OPEN_REFUSED;
    }
    unsigned depth = 16;
#ifdef OPUS_SM1_Q12
#ifdef OPUS_SM1_DEEMPHASIS
    if (packed)
#else
    if (packed && opus->channels == 2 && !opus->gain)
#endif
        depth = 28;
#endif
    *format = (struct codec_format){
        .rate = OGGOPUS_RATE,
        .frames = opus->samples,
        .channels = opus->channels,
        .depth = depth,
        .bits = 16,
        .preroll = OGGOPUS_PREROLL,
        .chunk_frames_max = OGGOPUS_PACKET_FRAMES,
    };
    *state = opus;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    return oggopus_next(state, data, bytes, offset, out);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    return oggopus_seek(state, frame, offset, start);
}

static void close(void *state)
{
    rv_free(self, state);
}

/* ---- the decoder ---- */

static void stop(void *state)
{
    struct oggopus_decoder *d = state;
    oggopus_decoder_clear(d);
    rv_free(self, d->decoder);
    rv_free(self, d);
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    struct oggopus_decoder *d = rv_alloc(self, sizeof *d);
    if (!d)
        return -1;
    d->q12 = format->depth == 28;
#ifdef OPUS_SM1_DEEMPHASIS
    /* CELT borrows synthesis planes. Only fallback frames need PCM space. */
    d->packed = packed;
#else
    d->packed = packed && !d->q12;
#endif
    d->decoder = rv_alloc(self, (uint32_t)opus_decoder_get_size(format->channels));
    if (!d->decoder || oggopus_decoder_init(d, framer)) {
        stop(d);
        return -1;
    }
    *state = d;
    return 0;
}

static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    struct oggopus_decoder *d = state;
    if (d->packed)
        return -1;
    const int16_t *pcm;
    int frames = oggopus_decode(d, chunk, bytes, &pcm, more);
    if (frames <= 0)
        return frames;
    if (d->wide_output) {
        planes[0] = d->wide_output;
        planes[1] = planes[0] + d->pcm_frames;
        return frames;
    }
    int32_t *left = d->pcm, *right = d->pcm + d->pcm_frames;
    /* Read each packed pair before expanding the right sample over it. */
    if (d->channels == 1) {
        for (int i = 0; i < frames; i++)
            left[i] = pcm[i];
    } else {
        int scale = d->q12 ? 4096 : 1;
        for (int i = 0; i < frames; i++) {
            int16_t pair[2];
            __builtin_memcpy(pair, pcm + 2 * i, sizeof pair);
            left[i] = pair[0] * scale;
            right[i] = pair[1] * scale;
        }
    }
    planes[0] = left;
    planes[1] = d->channels == 2 ? right : left;
    return frames;
}

#ifndef OPUS_SM1_DEEMPHASIS
static int decode_pcm16(void *state, const uint8_t *chunk, uint32_t bytes,
                        const int16_t **pcm, int *more)
{
    return oggopus_decode(state, chunk, bytes, pcm, more);
}

#endif

static void reset(void *state, uint64_t start)
{
    oggopus_reset(state, start);
}

static const struct codec_module service = {
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
#ifdef OPUS_SM1_DEEMPHASIS
    .sm1 = &opus_sm1,
#else
    .pcm16 = decode_pcm16,
#endif
};

static const struct rv_descriptor module = {
    .size = sizeof module,
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    packed = rv_extension_service("codec") != 0;
    return &module;
}
