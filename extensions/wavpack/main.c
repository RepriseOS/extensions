/* SPDX-License-Identifier: GPL-3.0-only */

/* WavPack: files named .wv play through the codec library. */

#include "codec.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "wv.h"

/* What decodes with CPU to spare for the screen. Up to 48 kHz: beyond 16
 * bits at most the ten decorrelation terms of WavPack's high mode. Above
 * 48 kHz, up to 96 kHz: files with at most the five terms of normal mode.
 * A 24-bit 48 kHz file in very high mode, 16 terms, takes half the CPU and
 * drops out while Cover Flow scrolls. The terms are the first block's.
 * Other files are refused. The player passes over them. */
enum {
    RATE_MAX = 96000,
    BITS_MAX = 32,
    WIDE_BITS = 16,
    WIDE_TERMS_MAX = 10,
    HIGH_RATE = 48000,
    HIGH_RATE_TERMS_MAX = 5,
};

static rv_extension_handle self;

static int claims(const char *path)
{
    uint32_t length = strlen(path);
    if (length < 3)
        return 0;
    path += length - 3;
    return path[0] == '.' && (path[1] | 0x20) == 'w' && (path[2] | 0x20) == 'v';
}

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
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
        .depth = WV_DEPTH,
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

static const struct codec codec = {
    .name = "WavPack",
    .rate_max = RATE_MAX,
    .bits_max = BITS_MAX,
    .claims = claims,
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
};

static void unload(void)
{
    codec_unbind(&codec);
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    codec_bind(&codec);
    return &extension;
}
