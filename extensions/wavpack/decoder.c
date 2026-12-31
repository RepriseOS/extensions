/* SPDX-License-Identifier: GPL-3.0-only */

/* The decoder module: the framer and the decoder of the codec library's WavPack
 * streams. */

#include "codec_module.h"
#include "wavpack_limits.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "wv.h"

static rv_extension_handle self;

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

static enum codec_open_result open(struct codec_stream *stream,
                                   struct codec_format *format, void **state)
{
    struct wv *wv = rv_alloc(self, sizeof *wv);
    if (!wv)
        return CODEC_OPEN_APPLE;
    struct wv_io io = {read_file, stream, codec_file_size(stream)};
    if (wv_open(wv, &io) || wv->rate > RATE_MAX ||
        (wv->bits > WIDE_BITS && wv->terms > WIDE_TERMS_MAX) ||
        (wv->rate > HIGH_RATE && wv->terms > HIGH_RATE_TERMS_MAX)) {
        rv_free(self, wv);
        return CODEC_OPEN_REFUSED;
    }
    *format = (struct codec_format){
        .rate = wv->rate,
        .frames = wv->samples,
        .channels = wv->channels,
        .depth = wv->bits <= 16 && wv->rate <= CODEC_RATE_MAX ? 16 : WV_DEPTH,
        .bits = wv->bits > BITS_MAX ? BITS_MAX : wv->bits,
        .preroll = 0,
        .chunk_frames_max = wv->block_samples,
    };
    *state = wv;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    return wv_next(state, data, bytes, offset, out);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    return wv_seek(state, frame, offset, start);
}

static void close(void *state)
{
    rv_free(self, state);
}

/* ---- the decoder ---- */

static void *allocate(void *context, uint32_t bytes)
{
    (void)context;
    return rv_alloc(self, bytes);
}

static void release(void *context, void *memory)
{
    (void)context;
    rv_free(self, memory);
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    (void)format;
    struct wv_decoder *d = rv_alloc(self, sizeof *d);
    if (!d)
        return -1;
    if (wv_decoder_init(d, framer, allocate, release, 0)) {
        rv_free(self, d);
        return -1;
    }
    *state = d;
    return 0;
}

static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    return wv_decode(state, chunk, bytes, planes, more);
}

static int decode_pcm16(void *state, const uint8_t *chunk, uint32_t bytes,
                        const int16_t **pcm, int *more)
{
    return wv_decode_pcm16(state, chunk, bytes, pcm, more);
}

static int decoder_interleaved(void *state, const uint8_t *chunk, uint32_t bytes,
                               const int32_t **pcm, int *more)
{
    return wv_decode_interleaved(state, chunk, bytes, pcm, more);
}

static void reset(void *state, uint64_t start)
{
    (void)start;
    wv_reset(state);
}

static void stop(void *state)
{
    wv_decoder_free(state);
    rv_free(self, state);
}

static const struct codec_module service = {
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
    .pcm16 = decode_pcm16,
    .interleaved = decoder_interleaved,
};

static const struct rv_descriptor module = {
    .size = sizeof module,
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
