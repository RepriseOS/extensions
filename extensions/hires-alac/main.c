/* SPDX-License-Identifier: GPL-3.0-only */

/* Hi-Res ALAC: plays Apple Lossless files of 24 bits, and those of 16 bits
 * above 48 kHz, through the codec library, which dithers 24-bit samples to
 * the 16 bits the iPod plays and halves rates above 48 kHz. Apple's player
 * truncates the low 8 bits of 24-bit ALAC. Every other .m4a file, 16-bit
 * ALAC up to 48 kHz and AAC included, stays with Apple's player, as does a
 * file this extension cannot read. */

#include "codec.h"
#include "codeclib.h" /* before decomp.h, as in libalac/alac.c */
#include "decomp.h"
#include "mp4.h"
#include "rv_api.h"
#include "rv_libc.h"

/* The library halves a rate above 48 kHz once. Below the 8 kHz floor of
 * Apple's parsers the file stays with Apple. Zero bytes after each packet
 * cover the decoder's bit reader, which loads a few bytes ahead. */
enum { RATE_MAX = 96000, APPLE_RATE_MAX = 48000, INPUT_PAD = 64 };

static rv_extension_handle self;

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

/* The codec shows only in the file's sample description, so every .m4a file
 * is claimed, those Apple plays too. */
static int claims(const char *path)
{
    return ends_with(path, ".m4a");
}

static uint32_t read_file(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    return codec_read(context, offset, buffer, bytes);
}

static void *allocate(void *context, uint32_t bytes)
{
    (void)context;
    return rv_alloc(self, bytes);
}

static void release(void *context, void *block)
{
    (void)context;
    rv_free(self, block);
}

/* Apple's player plays 16-bit ALAC up to 48 kHz on the SM1 coprocessor. */
static int accept(const struct mp4 *mp4)
{
    if (mp4->rate < CODEC_RATE_MIN || mp4->rate > RATE_MAX)
        return 0;
    return mp4->bits > 16 || mp4->rate > APPLE_RATE_MAX;
}

/* ---- the framer ---- */

struct framer {
    struct mp4 mp4;
    struct mp4_io io;
};

static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
{
    struct framer *f = rv_alloc(self, sizeof *f);
    if (!f)
        return CODEC_OPEN_APPLE;
    f->io = (struct mp4_io){read_file, allocate, release, stream, codec_file_size(stream)};
    if (mp4_open(&f->mp4, &f->io, accept) != MP4_ALAC) {
        rv_free(self, f);
        return CODEC_OPEN_APPLE;
    }
    *format = (struct codec_format){
        .rate = f->mp4.rate,
        .frames = f->mp4.frames,
        .channels = f->mp4.channels,
        .depth = ALAC_OUTPUT_DEPTH,
        .bits = f->mp4.bits,
        .preroll = 0,
        .chunk_frames_max = f->mp4.frame_length,
    };
    *state = f;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    (void)data;
    struct framer *f = state;
    return mp4_next(&f->mp4, bytes, offset, &out->start, &out->bytes, &out->consumed,
                    &out->frame, &out->frames);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    struct framer *f = state;
    mp4_seek(&f->mp4, frame, offset, start);
    return 0;
}

static void close(void *state)
{
    struct framer *f = state;
    mp4_close(&f->mp4, &f->io);
    rv_free(self, f);
}

/* ---- the decoder ---- */

struct decoder {
    alac_file alac;
    int32_t (*out)[ALAC_BLOCKSIZE];
    uint16_t (*shift)[ALAC_BLOCKSIZE];
    uint8_t *input;
    uint32_t capacity;
};

static void stop(void *state)
{
    struct decoder *d = state;
    rv_free(self, d->out);
    rv_free(self, d->shift);
    rv_free(self, d->input);
    rv_free(self, d);
}

/* The decoder runs on Apple's decode task, which needs no yield. */
static void no_yield(void)
{
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    (void)format;
    const struct mp4 *mp4 = &((const struct framer *)framer)->mp4;
    struct decoder *d = rv_alloc(self, sizeof *d);
    if (!d)
        return -1;
    d->out = rv_alloc(self, ALAC_MAX_CHANNELS * ALAC_BLOCKSIZE * sizeof(int32_t));
    d->shift = rv_alloc(self, ALAC_MAX_CHANNELS * ALAC_BLOCKSIZE * sizeof(uint16_t));
    d->capacity = mp4->largest + INPUT_PAD;
    d->input = rv_alloc(self, d->capacity);
    if (!d->out || !d->shift || !d->input) {
        stop(d);
        return -1;
    }
    /* alac_set_info reads the configuration after the 24 bytes of the boxes
     * around it in a QuickTime sample description. */
    uint8_t info[24 + MP4_CONFIG_BYTES] = {0};
    memcpy(info + 24, mp4->config, MP4_CONFIG_BYTES);
    alac_set_info(&d->alac, (char *)info);
    d->alac.shift_buffer = d->shift;
    *state = d;
    return 0;
}

/* One packet. A packet the decoder rejects, or one it reads past the end of,
 * is an error, and the library goes on with the next. */
static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    (void)more;
    struct decoder *d = state;
    if (!chunk)
        return 0;
    if (bytes > d->capacity - INPUT_PAD)
        return -1;
    memcpy(d->input, chunk, bytes);
    memset(d->input + bytes, 0, INPUT_PAD);
    int frames = alac_decode_frame(&d->alac, d->input, d->out, no_yield);
    if (frames < 0 || (uint32_t)d->alac.bytes_consumed > bytes)
        return -1;
    planes[0] = d->out[0];
    planes[1] = d->out[1];
    return frames;
}

/* Every packet decodes on its own. */
static void reset(void *state, uint64_t start_frame)
{
    (void)state;
    (void)start_frame;
}

static const struct codec codec = {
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
