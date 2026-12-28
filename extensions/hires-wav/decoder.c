/* SPDX-License-Identifier: GPL-3.0-only */

/* The decoder module: the framer and the decoder of the codec library's WAV and
 * AIFF streams. */

#include "codec_module.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "wav.h"
#include "wav_limits.h"

static rv_extension_handle self;

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

/* A WAV file Apple plays, and a file this decoder fails to read, go to
 * Apple's parser for the path. */
static enum codec_open_result open(struct codec_stream *stream,
                                   struct codec_format *format, void **state)
{
    struct wav *wav = rv_alloc(self, sizeof *wav);
    if (!wav)
        return CODEC_OPEN_APPLE;
    wav->decoded_block = 0;
    wav->read = read_file;
    wav->context = stream;
    wav->size = codec_file_size(stream);
    int parsed = wav_parse(wav);
    if (parsed || wav_stock(wav)) {
        rv_free(self, wav);
        return parsed == WAV_REFUSED ? CODEC_OPEN_REFUSED : CODEC_OPEN_APPLE;
    }
    *format = (struct codec_format){
        .rate = wav->rate,
        .frames = wav->frames,
        .channels = wav->channels == 1 ? 1 : 2,
        .depth = wav->depth,
        .bits = (uint8_t)(wav->bits > 32 ? 32 : wav->bits),
        .preroll = 0,
        .chunk_frames_max = WAV_CHUNK_FRAMES,
    };
    if (wav->format == WAV_INTEGER && wav->width == 3 && wav->bits == 24 &&
        wav->channels == 2 && wav->rate <= RATE_MAX) {
        wav->decoded_block = CODEC_SM1_PCM_FRAMES;
        format->chunk_frames_max = wav->decoded_block;
        codec_sm1_pcm24(stream, wav->big_endian);
    }
    *state = wav;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    return wav_next(state, data, bytes, offset, out);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    return wav_seek(state, frame, offset, start);
}

static void close(void *state)
{
    rv_free(self, state);
}

/* ---- the decoder ---- */

static void stop(void *state)
{
    struct wav_decoder *d = state;
    for (int i = 0; i < CODEC_PLANES; i++)
        rv_free(self, d->planes[i]);
    rv_free(self, d);
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    struct wav_decoder *d = rv_alloc(self, sizeof *d);
    if (!d)
        return -1;
    d->wav = *(const struct wav *)framer;
    d->convert = wav_converter_for(&d->wav);
    d->planes[0] = d->planes[1] = 0;
    uint32_t count = format->channels;
    if (d->wav.decoded_block)
        count = 0; /* Raw S24 goes straight from the cache to SM1. */
    else if (format->rate <= CODEC_RATE_MAX && format->depth == 16 &&
             format->bits <= 16)
        count = 1;
    for (uint32_t c = 0; c < count; c++) {
        d->planes[c] = rv_alloc(self, WAV_CHUNK_FRAMES * sizeof(int32_t));
        if (!d->planes[c]) {
            stop(d);
            return -1;
        }
    }
    *state = d;
    return 0;
}

static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    (void)more;
    return wav_decode(state, chunk, bytes, planes);
}

static int decode_pcm16(void *state, const uint8_t *chunk, uint32_t bytes,
                        const int16_t **pcm, int *more)
{
    (void)more;
    return wav_decode_pcm16(state, chunk, bytes, pcm);
}

/* Every chunk converts on its own. */
static void reset(void *state, uint64_t start)
{
    (void)state;
    (void)start;
}

static const struct codec_module service = {
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
    .pcm16 = decode_pcm16,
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
