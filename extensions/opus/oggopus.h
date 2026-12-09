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
    uint16_t preskip;
    int16_t gain; /* OpusHead's output gain, in Q8 dB */
    uint8_t channels;
    uint64_t samples; /* the stream's length at 48 kHz, after pre-skip */
};

enum { OGGOPUS_NOT_OPUS = -1, OGGOPUS_UNPLAYABLE = -2 };

/* 0 when the file is an Ogg Opus stream of one or two channels;
 * OGGOPUS_NOT_OPUS when its first packet is no OpusHead,
 * OGGOPUS_UNPLAYABLE for an Opus stream of another shape, a broken one or
 * one that shares the file with other streams. */
int oggopus_open(struct oggopus *opus, const struct ogg_io *io);
/* The framer's next and seek, as codec_framer defines them: the header
 * packets are dropped, frames are at 48 kHz after pre-skip. */
int oggopus_next(struct oggopus *opus, uint8_t *data, uint32_t bytes, uint64_t offset,
                 struct codec_chunk *out);
int oggopus_seek(struct oggopus *opus, uint64_t frame, uint64_t *offset, uint64_t *start);

/* The decoder: libopus and two planes of OGGOPUS_FRAME_FRAMES. A packet
 * longer than the planes is copied and decoded one frame per call. A stream
 * whose frames are longer than the planes gets planes of a whole packet from
 * its first such packet on. */
enum { OGGOPUS_FRAME_FRAMES = 960 /* 20 ms */ };

struct oggopus_decoder {
    struct OpusDecoder *decoder;
    int32_t *pcm;          /* two planes; the 16-bit output shares the second */
    uint32_t plane_frames; /* OGGOPUS_FRAME_FRAMES or OGGOPUS_PACKET_FRAMES */
    uint32_t skip;         /* output frames to drop: the pre-skip at the stream's start */
    uint16_t preskip;
    uint8_t *packet;       /* the copy of a packet longer than the planes */
    uint32_t capacity;
    uint32_t offset[48];   /* each frame's start in the copy */
    int16_t size[48];
    uint8_t toc;
    uint8_t count, next;   /* the copy's frames, and the next one to decode */
    uint8_t channels;
};

/* Sets up the decoder from what the framer read of OpusHead; `decoder`
 * comes from the caller, the planes from _ogg_malloc. 0 on success. */
int oggopus_decoder_init(struct oggopus_decoder *d, const struct oggopus *opus);
/* Frees the planes and the packet copy. */
void oggopus_decoder_clear(struct oggopus_decoder *d);
/* One packet, or the next frame of the last one, into planes, as
 * codec_decoder's decode defines it: its frames, 0 for a packet within the
 * pre-skip, negative for one libopus rejects. */
int oggopus_decode(struct oggopus_decoder *d, const uint8_t *chunk, uint32_t bytes,
                   int32_t **planes, int *more);
/* After a seek: the decoder state resets and the frames of the last packet
 * not delivered yet are dropped. With `start` 0 the seek landed on the
 * first audio page, whose output starts with the encoder's priming samples:
 * the pre-skip is dropped again. */
void oggopus_reset(struct oggopus_decoder *d, uint64_t start);

#endif
