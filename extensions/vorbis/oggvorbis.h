/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef OGGVORBIS_H
#define OGGVORBIS_H
#include "codec.h"
#include "ivorbiscodec.h"
#include "ogg.h"
#include <stdint.h>

/* Tremor's samples have 24 fractional bits: full scale is 1 << 24. The setup
 * header holds the codebooks and goes to the heap; a larger one is refused. */
enum { OGGVORBIS_DEPTH = 25, OGGVORBIS_MODES_MAX = 64, OGGVORBIS_SETUP_MAX = 16384 };

/* The identification header's length. */
enum { OGGVORBIS_IDENT_BYTES = 30 };

/* The framer: the Ogg stream, what the identification and setup headers say
 * about block sizes, for the length of each packet, and the two headers
 * themselves for the decoder's start. */
struct oggvorbis {
    struct ogg ogg;
    uint32_t rate;
    uint8_t channels;
    uint64_t samples;
    uint16_t blocksize[2];
    uint8_t modes;      /* 0 when the mode table stays unknown: packet lengths are then 0 */
    uint8_t mode_bits;  /* bits of the mode number in a packet */
    uint8_t long_block[OGGVORBIS_MODES_MAX]; /* 1 for a mode of the long block size */
    uint16_t previous;  /* the last packet's block size, 0 at a start */
    uint8_t ident[OGGVORBIS_IDENT_BYTES];
    uint8_t *setup;     /* the setup header, from io->alloc; the caller frees it */
    uint32_t setup_bytes;
};

enum { OGGVORBIS_NOT_VORBIS = -1, OGGVORBIS_UNPLAYABLE = -2, OGGVORBIS_NO_MEMORY = -3 };

/* 0 when the file is an Ogg Vorbis stream of one or two channels;
 * OGGVORBIS_NOT_VORBIS when its first packet is no Vorbis identification
 * header, OGGVORBIS_UNPLAYABLE for a Vorbis stream of another shape or one
 * that shares the file with other streams, and OGGVORBIS_NO_MEMORY when the
 * setup header finds no room. */
int oggvorbis_open(struct oggvorbis *vorbis, const struct ogg_io *io);
/* The framer's next and seek, as codec_framer defines them: the header
 * packets are dropped. */
int oggvorbis_next(struct oggvorbis *vorbis, uint8_t *data, uint32_t bytes, uint64_t offset,
                   struct codec_chunk *out);
int oggvorbis_seek(struct oggvorbis *vorbis, uint64_t frame, uint64_t *offset, uint64_t *start);

/* The decoder: Tremor's synthesis state. */
struct oggvorbis_decoder {
    vorbis_info info;
    vorbis_dsp_state dsp;
    vorbis_block block;
    uint8_t ready; /* both headers in, synthesis set up */
    uint8_t channels;
};

/* Sets the synthesis up from the headers the framer kept; 0 on success. */
int oggvorbis_decoder_init(struct oggvorbis_decoder *d, const struct oggvorbis *vorbis);
/* One packet into planes: its frames, 0 for a packet without output,
 * negative for one Tremor rejects. */
int oggvorbis_decode(struct oggvorbis_decoder *d, const uint8_t *chunk, uint32_t bytes,
                     int32_t **planes);
/* After a seek: the synthesis restarts, so the first packet gives no output. */
void oggvorbis_reset(struct oggvorbis_decoder *d);
void oggvorbis_decoder_clear(struct oggvorbis_decoder *d);

#endif
