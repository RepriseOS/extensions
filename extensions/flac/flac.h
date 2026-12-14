/* SPDX-License-Identifier: GPL-3.0-only */

/* A FLAC stream for Rockbox's frame decoder, in the two halves the codec
 * library runs: the framer reads the metadata, cuts the file into frames
 * and seeks by frame headers; the decoder takes one frame at a time. Both
 * follow the FLAC format specification (RFC 9639). */

#ifndef FLAC_H
#define FLAC_H
#include "codec.h"
#include "decoder.h" /* libffmpegFLAC */
#include <stdint.h>

/* The largest block the extension takes: 4096 is libFLAC's default and
 * 16384 the most its encoder writes in the subset. The decoder's planes
 * grow with the block: two of int32 and, for 32-bit stereo, one of int64
 * for the 33-bit side channel. */
enum { FLAC_BLOCK_MAX = 16384 };
/* The most channels the extension takes. */
enum { FLAC_CHANNELS_MAX = 2 };

/* What STREAMINFO says, and where the frames start. */
struct flac_info {
    uint32_t rate;
    uint8_t channels, bps;
    uint16_t min_blocksize, max_blocksize;
    uint32_t min_framesize, max_framesize; /* 0 when unknown */
    uint64_t samples;
    uint64_t first_frame; /* the file offset of the first frame */
    uint64_t seektable;   /* the file offset of the SEEKTABLE's points, 0 without one */
    uint32_t seekpoints;
};

/* High-rate PCM goes straight to the SM1 FIR's packed 24-bit input. */
static inline uint8_t flac_output_depth(const struct flac_info *info)
{
    if (info->bps == 24 && info->rate > CODEC_RATE_MAX && info->rate <= 2 * CODEC_RATE_MAX)
        return 24;
    return FLAC_OUTPUT_DEPTH;
}

struct flac_io {
    uint32_t (*read)(void *context, uint64_t offset, void *buffer, uint32_t bytes);
    void *context;
    uint64_t size;
};

/* A frame header: its first sample, block size and length in bytes. */
struct flac_header {
    uint64_t sample;
    uint32_t blocksize, bytes;
};

int flac_parse_header(const struct flac_info *info, const uint8_t *at, uint32_t bytes,
                      struct flac_header *out);

/* The framer's state: the metadata, and the frame under its scan, so that a
 * call with more of the same bytes goes on where the last one stopped. */
struct flac {
    struct flac_io io;
    struct flac_info info;
    struct {
        uint64_t offset;          /* the frame's file offset; valid with `known` */
        struct flac_header header;
        uint32_t at;              /* scanned for the next header up to here */
        uint8_t known;
    } scan;
};

enum { FLAC_UNPLAYABLE = -1, FLAC_NO_MEMORY = -2 };

/* Reads the metadata; 0 when the file is a FLAC stream the decoder plays. */
int flac_open(struct flac *flac, const struct flac_io *io);
/* The framer's next and seek, as codec_framer defines them. */
int flac_next(struct flac *flac, uint8_t *data, uint32_t bytes, uint64_t offset,
              struct codec_chunk *out);
int flac_seek(struct flac *flac, uint64_t frame, uint64_t *offset, uint64_t *start);

/* The decoder's state: the frame decoder's context and the stream's facts,
 * which each frame's header is checked against. */
struct flac_decoder {
    FLACContext context;
    struct flac_info info;
};

/* Sets the decoder up from what the framer read and allocates the planes
 * with `alloc`; FLAC_NO_MEMORY when that fails. */
int flac_decoder_init(struct flac_decoder *d, const struct flac_info *info,
                      void *(*alloc)(void *context, uint32_t bytes), void *context);
/* The frame CRC-16 over at[0..bytes), in crc16.c. */
uint16_t flac_crc16(const uint8_t *at, uint32_t bytes);
/* Decodes one frame into planes; its frames, negative for a frame the
 * decoder cannot read. A frame that fails its CRC-16 comes out as silence. */
int flac_decode(struct flac_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes);

#endif
