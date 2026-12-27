/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef OGGOPUS_H
#define OGGOPUS_H
#include "codec.h"
#include "ogg.h"
#include <stdint.h>

/* Opus decodes at 48 kHz; one packet holds at most 120 ms. */
enum {
    OGGOPUS_RATE = 48000,
    OGGOPUS_PACKET_FRAMES = 5760,
    /* 80 ms, as RFC 7845 asks before a seek target, and one 20 ms packet to land on. */
    OGGOPUS_PREROLL = 4800,
};

/* The framer: the Ogg stream and what OpusHead said. */
struct oggopus {
    struct ogg ogg;
    enum ogg_tail_status tail_status;
    uint16_t preskip;
    int16_t gain; /* OpusHead's output gain, in Q8 dB */
    uint8_t channels;
    uint64_t samples; /* the stream's length at 48 kHz, after pre-skip */
};

enum { OGGOPUS_NOT_OPUS = -1, OGGOPUS_HEAD = -16, OGGOPUS_MAPPING = -17,
       OGGOPUS_MULTIPLEX = -18, OGGOPUS_TAGS = -19, OGGOPUS_TAG_PAGE = -20,
       OGGOPUS_GRANULE = -21 };

/* 0 when the file is an Ogg Opus stream of one or two channels;
 * OGGOPUS_NOT_OPUS when its first packet is no OpusHead,
 * another negative status for an Opus stream of another shape, a broken one or
 * one that shares the file with other streams. */
int oggopus_open(struct oggopus *opus, const struct ogg_io *io);
/* The framer's next and seek, as codec_framer defines them: the header
 * packets are dropped, frames are at 48 kHz after pre-skip. */
int oggopus_next(struct oggopus *opus, uint8_t *data, uint32_t bytes, uint64_t offset,
                 struct codec_chunk *out);
int oggopus_seek(struct oggopus *opus, uint64_t frame, uint64_t *offset, uint64_t *start);

/* Longer packets are decoded one Opus frame per call. If an individual
 * frame exceeds this capacity, the PCM buffer grows to a whole packet. */
enum { OGGOPUS_FRAME_FRAMES = 960 /* 20 ms */ };

struct oggopus_decoder {
    struct OpusDecoder *decoder;
    int32_t *pcm;          /* packed output or two planar buffers */
    uint8_t packed, q12;
    int32_t *wide_output;  /* first Q12 sample after pre-skip, or NULL for S16 */
    uint32_t pcm_frames; /* OGGOPUS_FRAME_FRAMES or OGGOPUS_PACKET_FRAMES */
    uint32_t skip;         /* output frames to drop: the pre-skip at the stream's start */
    uint16_t preskip;
    uint8_t *packet;       /* a copy retained across frame decodes */
    uint32_t capacity;
    uint32_t offset[48];   /* each frame's start in the copy */
    int16_t size[48];
    uint8_t toc;
    uint8_t count, next;   /* the copy's frames, and the next one to decode */
    uint8_t channels;
#ifdef OPUS_SM1_DEEMPHASIS
    int32_t history[2], gain;
    int apply_gain;
    const int32_t *synthesis[2];
    uint32_t trim;
    const int16_t *samples;
    uint64_t at, total;
    uint32_t used, pending;
    int more;
#endif
};

#ifdef OPUS_SM1_DEEMPHASIS
extern const struct codec_sm1_decoder opus_sm1;
int opus_sm1_mode(void);
int32_t opus_sm1_gain(int16_t gain);
int32_t opus_sm1_history(const int32_t *x, uint32_t n, int32_t seed);
#endif

/* Sets up the decoder from what the framer read of OpusHead; `decoder`
 * comes from the caller, the PCM buffer from _ogg_malloc. 0 on success. */
int oggopus_decoder_init(struct oggopus_decoder *d, const struct oggopus *opus);
/* Frees the PCM buffer and the packet copy. */
void oggopus_decoder_clear(struct oggopus_decoder *d);
/* Decode a packet or its next frame as interleaved S16 or planar Q12 (wide_output). Return the frame
 * count, zero when pre-skip covers the output, or a negative decode error. */
int oggopus_decode(struct oggopus_decoder *d, const uint8_t *chunk, uint32_t bytes,
                   const int16_t **pcm, int *more);
/* After a seek: the decoder state resets and the frames of the last packet
 * not delivered yet are dropped. With `start` 0 the seek landed on the
 * first audio page, whose output starts with the encoder's priming samples:
 * the pre-skip is dropped again. */
void oggopus_reset(struct oggopus_decoder *d, uint64_t start);

#endif
