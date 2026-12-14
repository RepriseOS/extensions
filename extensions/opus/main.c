/* SPDX-License-Identifier: GPL-3.0-only */

/* Opus: Ogg Opus files named .opus, .ogg or .oga play through the codec
 * library. Other Ogg files go on to the next codec. */

#include "codec.h"
#include "oggopus.h"
#include "opus.h"
#include "rv_api.h"
#include "rv_libc.h"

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

static int claims(const char *path)
{
    return ends_with(path, ".opus") || ends_with(path, ".ogg") || ends_with(path, ".oga");
}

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

static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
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
    *format = (struct codec_format){
        .rate = OGGOPUS_RATE,
        .frames = opus->samples,
        .channels = opus->channels,
        .depth = 16,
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
    d->packed = (uint8_t)packed;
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
    int32_t *left = d->pcm, *right = d->pcm + d->pcm_frames;
    /* Read each packed pair before expanding the right sample over it. */
    if (d->channels == 1) {
        for (int i = 0; i < frames; i++)
            left[i] = pcm[i];
    } else {
        for (int i = 0; i < frames; i++) {
            int16_t pair[2];
            __builtin_memcpy(pair, pcm + 2 * i, sizeof pair);
            left[i] = pair[0];
            right[i] = pair[1];
        }
    }
    planes[0] = left;
    planes[1] = d->channels == 2 ? right : left;
    return frames;
}

static int decode_pcm16(void *state, const uint8_t *chunk, uint32_t bytes, const int16_t **pcm,
                        int *more)
{
    return oggopus_decode(state, chunk, bytes, pcm, more);
}

static void reset(void *state, uint64_t start)
{
    oggopus_reset(state, start);
}

static const struct codec codec = {
    .name = "Opus",
    .rate_max = OGGOPUS_RATE,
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
    const struct codec_service *service = rv_extension_service("codec");
    packed = service != 0;
    if (packed)
        service->bind_pcm16(&codec, decode_pcm16);
    else
        codec_bind(&codec);
    return &extension;
}
