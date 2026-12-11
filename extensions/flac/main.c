/* SPDX-License-Identifier: GPL-3.0-only */

/* FLAC: files named .flac play through the codec library. */

#include "codec.h"
#include "flac.h"
#include "sm1_packet.h"
#include "rv_api.h"
#include "rv_libc.h"

/* What decodes with CPU to spare for the screen: up to 32 bits at 96 kHz.
 * Files above 96 kHz are refused, and the player passes over them. */
enum { RATE_MAX = 96000, BITS_MAX = 32 };

rv_extension_handle flac_self;

static int claims(const char *path)
{
    uint32_t length = strlen(path);
    static const char suffix[] = ".flac";
    if (length < sizeof suffix - 1)
        return 0;
    path += length - (sizeof suffix - 1);
    for (uint32_t i = 0; i < sizeof suffix - 1; i++) {
        char c = path[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return 0;
    }
    return 1;
}

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

/* ---- the framer ---- */

static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
{
    struct flac *flac = rv_alloc(flac_self, sizeof *flac);
    if (!flac)
        return CODEC_OPEN_APPLE;
    struct flac_io io = {read_file, stream, codec_file_size(stream)};
    const struct flac_info *info = &flac->info;
    if (flac_open(flac, &io) || info->rate > RATE_MAX) {
        rv_free(flac_self, flac);
        return CODEC_OPEN_REFUSED;
    }
    *format = (struct codec_format){
        .rate = info->rate,
        .frames = info->samples,
        .channels = info->channels,
        .depth = flac_output_depth(info),
        .bits = info->bps,
        .preroll = 0,
        .chunk_frames_max = info->max_blocksize,
    };
    *state = flac;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    return flac_next(state, data, bytes, offset, out);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    return flac_seek(state, frame, offset, start);
}

static void close(void *state)
{
    rv_free(flac_self, state);
}

/* ---- the decoder ---- */

struct flac_session {
    uint8_t use_sm1;
    void *inner;
};

static void *allocate(void *context, uint32_t bytes)
{
    (void)context;
    return rv_alloc(flac_self, bytes);
}

static void stop(void *state)
{
    struct flac_session *s = state;
    if (s->use_sm1) {
        flac_sm1_stop(s->inner);
    } else if (s->inner) {
        struct flac_decoder *d = s->inner;
        for (int i = 0; i < 2; i++)
            rv_free(flac_self, d->context.decoded[i]);
        rv_free(flac_self, d->context.side);
        rv_free(flac_self, d);
    }
    rv_free(flac_self, s);
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    struct flac_session *s = rv_alloc(flac_self, sizeof *s);
    if (!s)
        return -1;
    if (flac_sm1_supports(format)) {
        s->use_sm1 = 1;
        if (flac_sm1_start(&s->inner, format, framer)) {
            rv_free(flac_self, s);
            return -1;
        }
    } else {
        s->use_sm1 = 0;
        struct flac_decoder *d = rv_alloc(flac_self, sizeof *d);
        if (!d) {
            rv_free(flac_self, s);
            return -1;
        }
        if (flac_decoder_init(d, &((const struct flac *)framer)->info, allocate, 0)) {
            s->inner = d;
            stop(s);
            return -1;
        }
        s->inner = d;
    }
    *state = s;
    return 0;
}

static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    (void)more;
    struct flac_session *s = state;
    return flac_decode(s->inner, chunk, bytes, planes);
}

static void reset(void *state, uint64_t start_frame)
{
    struct flac_session *s = state;
    if (s->use_sm1)
        flac_sm1_reset(s->inner, start_frame);
}

static int sm1_packet(void *state, const struct codec_packet_source *source, uint8_t **data,
                      uint32_t *bytes, uint64_t *first, uint32_t *frames)
{
    struct flac_session *s = state;
    if (!s || !s->use_sm1)
        return -1;
    return flac_sm1_packet(s->inner, source, data, bytes, first, frames);
}

static const struct codec_sm1_decoder sm1_decoder = {
    &flac_sm1_image,
    sm1_packet,
    flac_sm1_supports,
};

static const struct codec codec = {
    .name = "FLAC",
    .rate_max = RATE_MAX,
    .bits_max = BITS_MAX,
    .claims = claims,
    .framer = {open, next, seek, close},
    .decoder = {start, decode, reset, stop},
};

static void unload(void)
{
    codec_unbind(&codec);
    flac_sm1_release();
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    flac_self = handle;
    codec_bind_sm1(&codec, &sm1_decoder);
    return &extension;
}
