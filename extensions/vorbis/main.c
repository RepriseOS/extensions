/* SPDX-License-Identifier: GPL-3.0-only */

/* Vorbis: Ogg Vorbis files named .ogg or .oga play through the codec
 * library. Other Ogg files go on to the next codec. */

#include "codec.h"
#include "oggvorbis.h"
#include "rv_api.h"
#include "rv_libc.h"

/* The rates Tremor decodes in real time; faster files are refused, and the
 * player passes over them. */
enum { RATE_MAX = 48000 };
/* More than Tremor allocates for a file, 140-150 KB in many small blocks.
 * Tremor does not check its allocations. The decoder's start makes sure
 * this much is free on the heap. */
enum { HEADROOM = 192 * 1024 };

static rv_extension_handle self;

/* Tremor's allocator. A block keeps its size in front of it for realloc. */
void *ogg_malloc(size_t bytes)
{
    if (bytes > UINT32_MAX - sizeof(uint32_t) * 2)
        return 0;
    uint32_t *block = rv_alloc(self, bytes + sizeof(uint32_t) * 2);
    if (!block)
        return 0;
    block[0] = bytes;
    return block + 2;
}

void *ogg_calloc(size_t count, size_t bytes)
{
    if (bytes && count > UINT32_MAX / bytes)
        return 0;
    return ogg_malloc(count * bytes); /* rv_alloc clears */
}

void ogg_free(void *memory)
{
    if (memory)
        rv_free(self, (uint32_t *)memory - 2);
}

void *ogg_realloc(void *memory, size_t bytes)
{
    void *moved = ogg_malloc(bytes);
    if (moved && memory) {
        uint32_t had = ((uint32_t *)memory)[-2];
        memcpy(moved, memory, had < bytes ? had : bytes);
        ogg_free(memory);
    }
    return moved;
}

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
    return ends_with(path, ".ogg") || ends_with(path, ".oga");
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

/* ---- the framer ---- */

static void close(void *state);

static enum codec_open_result open(struct codec_stream *stream, struct codec_format *format,
                                   void **state)
{
    struct oggvorbis *vorbis = rv_alloc(self, sizeof *vorbis);
    if (!vorbis)
        return CODEC_OPEN_APPLE;
    struct ogg_io io = {read_file, stream, codec_file_size(stream), allocate};
    int status = oggvorbis_open(vorbis, &io);
    if (!status && vorbis->rate > RATE_MAX)
        status = OGGVORBIS_UNPLAYABLE;
    if (status) {
        close(vorbis);
        return status == OGGVORBIS_UNPLAYABLE ? CODEC_OPEN_REFUSED : CODEC_OPEN_APPLE;
    }
    *format = (struct codec_format){
        .rate = vorbis->rate,
        .frames = vorbis->samples,
        .channels = vorbis->channels,
        .depth = OGGVORBIS_DEPTH,
        .bits = 16,
        .preroll = vorbis->blocksize[1], /* one packet, of the long block at most */
        .chunk_frames_max = vorbis->blocksize[1] / 2,
    };
    *state = vorbis;
    return CODEC_OPEN_STARTED;
}

static int next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                struct codec_chunk *out)
{
    return oggvorbis_next(state, data, bytes, offset, out);
}

static int seek(void *state, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    return oggvorbis_seek(state, frame, offset, start);
}

static void close(void *state)
{
    struct oggvorbis *vorbis = state;
    rv_free(self, vorbis->setup);
    rv_free(self, vorbis);
}

/* ---- the decoder ---- */

static void stop(void *state)
{
    oggvorbis_decoder_clear(state);
    rv_free(self, state);
}

static int start(void **state, const struct codec_format *format, const void *framer)
{
    (void)format;
    if (rv_heap_free_bytes() < HEADROOM)
        return -1;
    struct oggvorbis_decoder *d = rv_alloc(self, sizeof *d);
    if (!d)
        return -1;
    if (oggvorbis_decoder_init(d, framer)) {
        stop(d);
        return -1;
    }
    *state = d;
    return 0;
}

static int decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                  int *more)
{
    (void)more;
    return oggvorbis_decode(state, chunk, bytes, planes);
}

static void reset(void *state, uint64_t start)
{
    (void)start;
    oggvorbis_reset(state);
}

static const struct codec codec = {
    .name = "Vorbis",
    .rate_max = RATE_MAX,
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
