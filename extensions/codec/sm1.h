/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef CODEC_SM1_H
#define CODEC_SM1_H
#include "codec.h"

enum { SM1_FRAMES = CODEC_SM1_PCM_FRAMES, SM1_HEADER = 8, SM1_PACKET_MAX = 4096 };
enum {
    SM1_WIDE_FRAMES = 508,      /* 8 + 508 * 8 = 4072 <= 4096 */
    SM1_FIR_FRAMES = 336,       /* 8 + 336 * 2 * 6 = 4040 <= 4096 */
    SM1_FIR_PRIME_FRAMES = 304, /* 8 + (62 + 304 * 2) * 6 = 4028 <= 4096 */
    SM1_BRIDGE_FRAMES = SM1_WIDE_FRAMES,
    SM1_PACKED16 = 32,
    SM1_WIDE = 64,
    SM1_DITHER = 16,
};
uint32_t sm1_advance_noise(uint32_t seed, uint32_t steps);
uint32_t decoder_sm1_controller(const void *next);
int decoder_sm1_stream(uint32_t id);
uint32_t sm1_init_image(const void *next);
uint32_t sm1_decode_image(const void *next);
#endif
