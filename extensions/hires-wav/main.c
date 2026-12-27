/* SPDX-License-Identifier: GPL-3.0-only */

/* Hi-Res WAV/AIFF: plays the WAV files Apple's parser rejects (more than 16
 * bits, above 48 kHz, floats or WAVE_FORMAT_EXTENSIBLE), AIFF files and
 * AIFF-C files of the types wav.c reads, through the codec library. A WAV
 * file Apple plays stays with Apple, as does an AIFF-C file of another type.
 * Files with more than two channels are refused. */

#include "codec.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "wav.h"

/* The highest rate the library takes, halved once, and the deepest
 * samples: 32-bit integers and floats keep their top bits. */
enum { RATE_MAX = 96000, BITS_MAX = 32 };

static rv_extension_handle self;
static int packed;

static int ends_with(const char *path, const char *suffix)
{
    uint32_t length = strlen(path), tail = strlen(suffix);
    if (length < tail)
        return 0;
    path += length - tail;
    for (uint32_t i = 0; i < tail; i++) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return 0;
    }
    return 1;
}

static int is_aiff(const char *path)
{
    return ends_with(path, ".aif") || ends_with(path, ".aiff") || ends_with(path, ".aifc") ||
           ends_with(path, ".afc");
}

/* Whether a WAV file needs decoding shows only in its header, so every WAV
 * file is claimed, those Apple plays too. */
static int claims(const char *path)
{
    return is_aiff(path) || ends_with(path, ".wav");
}

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

/* A WAV file Apple plays, and a file this decoder fails to read, go to
 * Apple's parser for the path. */
static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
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
    else if (packed && format->rate <= CODEC_RATE_MAX && format->depth == 16 && format->bits <= 16)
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

static const struct codec codec = {
    .claims = claims,
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
};

/* (writer, key, value, indent): the WAV and AIFF codec limits. */
static uint32_t on_rate(uint32_t writer, uint32_t key, uint32_t value, uint32_t indent,
                        const void *hook)
{
    (void)value;
    return rv_hook_next(hook, writer, key, RATE_MAX, indent, 0, 0);
}

static uint32_t on_bits(uint32_t writer, uint32_t key, uint32_t value, uint32_t indent,
                        const void *hook)
{
    (void)value;
    return rv_hook_next(hook, writer, key, BITS_MAX, indent, 0, 0);
}

static void unload(void)
{
    codec_unbind(&codec);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_SysInfo_WAVMaximumSampleRate_call, on_rate),
    RV_HOOK_FILTER(RV_SITE_SysInfo_AIFFMaximumSampleRate_call, on_rate),
    RV_HOOK_FILTER(RV_SITE_SysInfo_WAVMaximumBitDepth_call, on_bits),
    RV_HOOK_FILTER(RV_SITE_SysInfo_AIFFMaximumBitDepth_call, on_bits),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    const struct codec_service *service = rv_extension_service("codec");
    packed = service && service->bind_pcm16;
    if (packed)
        service->bind_pcm16(&codec, decode_pcm16);
    else
        codec_bind(&codec);
    return &extension;
}
