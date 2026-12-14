/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CODEC_RATE_H
#define CODEC_RATE_H
#include "codec.h"

enum {
    RATE_STAGES_MAX = 1, /* 96 kHz to 48 kHz */
    RATE_CHUNK = 256,    /* outputs per rate_take from a halving stage */
};

struct halver;

/* Decoded frames on their way to the output, halved in rate `stages` times.
 * rate_feed hands over a decoder's planes; rate_take gives the frames ready
 * for the output, straight from those planes without a stage. */
struct rate {
    uint8_t channels, stages;
    struct halver *stage[RATE_STAGES_MAX];
    int32_t *in[CODEC_PLANES]; /* the fed planes, `in_left` frames from `in_at` on */
    uint32_t in_at, in_left;
    uint8_t ended;
};

/* The halving stages a rate needs to reach CODEC_RATE_MAX, or -1 above them. */
int rate_stages(uint32_t rate);
/* A stream's length after `stages`. */
uint64_t rate_frames(uint8_t stages, uint64_t frames);
/* Input frames a seek starts early so that the stages hold real input by
 * the target. */
uint32_t rate_lead(uint8_t stages);
/* Allocates the stages; 0 on success. */
int rate_init(struct rate *rate, uint8_t channels, uint8_t stages);
/* Frees the stages and leaves no input held, so rate_reset does nothing. */
void rate_free(struct rate *rate);
/* Forgets the input held, after a seek. */
void rate_reset(struct rate *rate);
/* Hands over `frames` frames in planes[0..channels-1], which stay valid until
 * rate_take has returned 0. The array `planes` itself is read here only. */
void rate_feed(struct rate *rate, int32_t *const *planes, uint32_t frames);
/* Marks the end of the stream: the stages drain the frames they hold. */
void rate_end(struct rate *rate);
/* Frames ready for the output, in planes[0..channels-1]: at most RATE_CHUNK
 * from a stage, all that is left from a fed block without one. 0 when the
 * stages need more input. */
uint32_t rate_take(struct rate *rate, int32_t **planes);

#endif
