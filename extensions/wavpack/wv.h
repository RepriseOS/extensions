/* SPDX-License-Identifier: GPL-3.0-only */

/* A WavPack stream for Rockbox's libwavpack, in the two halves the codec
 * library runs: the framer reads the first block's header and metadata,
 * cuts the file into blocks and seeks by block headers; the decoder takes
 * one block at a time, in slices of WV_SLICE frames. A block decodes on its
 * own: it carries its decorrelation terms, weights, history and entropy
 * state. */

#ifndef WV_H
#define WV_H
#include "codec.h"
#include "wavpack.h"
#include <stdint.h>

/* Samples come out of libwavpack with 28 bits and a sign. */
enum { WV_DEPTH = 29, WV_SLICE = 1024, WV_HEADER_BYTES = 32 };

struct wv_io {
    uint32_t (*read)(void *context, uint64_t offset, void *buffer, uint32_t bytes);
    void *context;
    uint64_t size;
};

/* The framer's state: what the first block says. */
struct wv {
    struct wv_io io;
    uint32_t rate;
    uint8_t channels, bits;
    uint8_t terms;  /* decorrelation passes of the first block */
    uint64_t samples;
    uint64_t first;        /* the file offset of the first block */
    uint32_t first_index;  /* the first block's first sample */
    uint32_t first_bytes;  /* its size */
    uint32_t block_samples; /* of the first block, at least WV_SLICE */
    uint32_t first_samples; /* of the first block */
    uint32_t skip;         /* bytes of a block too large for a chunk still to drop */
};

enum { WV_UNPLAYABLE = -1 };

/* Reads the first block; 0 when the file is a WavPack stream of one or two
 * channels. */
int wv_open(struct wv *wv, const struct wv_io *io);
/* The framer's next and seek, as codec_framer defines them. */
int wv_next(struct wv *wv, uint8_t *data, uint32_t bytes, uint64_t offset,
            struct codec_chunk *out);
int wv_seek(struct wv *wv, uint64_t frame, uint64_t *offset, uint64_t *start);

/* The decoder's state: libwavpack's context, its own copy of the block in
 * progress, which outlives the chunk in the cache, and a slice of output.
 * The copy grows to the largest block seen through `alloc` and `free`. */
struct wv_decoder {
    WavpackContext context;
    void *(*alloc)(void *context, uint32_t bytes);
    void (*free)(void *context, void *memory);
    void *alloc_context;
    uint8_t *block;    /* the copy */
    uint32_t capacity; /* its bytes */
    uint32_t left;     /* frames of the block still to decode, 0 between blocks */
    uint8_t channels;
    int32_t interleaved[2 * WV_SLICE];
    union {
        int32_t right[WV_SLICE];
        int16_t packed[2 * WV_SLICE];
    };
};

void wv_split_stereo(int32_t *interleaved, int32_t *right, uint32_t frames);

/* Sets the decoder up and copies the first block's room; 0 on success. */
int wv_decoder_init(struct wv_decoder *d, const struct wv *wv,
                    void *(*alloc)(void *context, uint32_t bytes),
                    void (*free)(void *context, void *memory), void *context);
/* One slice of a block into planes, as codec_decoder's decode: a chunk
 * starts a block, no chunk continues the last one. */
int wv_decode(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
              int *more);
int wv_decode_pcm16(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes,
                    const int16_t **pcm, int *more);
/* Borrow libwavpack's WV_DEPTH samples until the next decode. */
int wv_decode_interleaved(struct wv_decoder *d, const uint8_t *chunk, uint32_t bytes,
                          const int32_t **pcm, int *more);
/* After a seek: a block in progress is dropped. */
void wv_reset(struct wv_decoder *d);
/* Frees the block copy, before the state itself. */
void wv_decoder_free(struct wv_decoder *d);

#endif
