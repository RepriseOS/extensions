/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef CODEC_SM1_H
#define CODEC_SM1_H
#include "codec.h"
#include "sm1_image.h"

enum { SM1_FRAMES = CODEC_SM1_PCM_FRAMES, SM1_HEADER = 8 };
enum {
    /* Keep wide stereo slices aligned to 512-frame decoder boundaries. */
    SM1_WIDE_FRAMES = SM1_FRAMES,
    SM1_PACKET_MAX = SM1_HEADER + SM1_WIDE_FRAMES * 2 * sizeof(int32_t),
    SM1_FIR_FRAMES = 336,       /* 8 + 336 * 2 * 6 = 4040 <= 4096 */
    SM1_FIR_PRIME_FRAMES = 304, /* 8 + (62 + 304 * 2) * 6 = 4028 <= 4096 */
    SM1_BRIDGE_FRAMES = SM1_WIDE_FRAMES,
    SM1_PACKED16 = 32,
    SM1_MONO16 = 33,
    SM1_WIDE = 64,
    SM1_PLANAR = 128,
    SM1_SINGLE = 160,
    SM1_DITHER = 16,
};

/* One transfer to the coprocessor. */
union sm1_packet {
    uint8_t bytes[SM1_PACKET_MAX];
    struct {
        uint8_t header[SM1_HEADER];
        int32_t samples[SM1_WIDE_FRAMES * CODEC_PLANES];
    } wide;
    struct {
        uint8_t header[SM1_HEADER];
        int16_t samples[SM1_FRAMES * 2];
    } packed;
};

/* What a stream needs that plays as PCM packets: the packet, the raw samples a
 * chunk left over, and the SM1 program with its records. It is on the heap
 * while a stream or the decoder holds it and SM1_KEEP_MS longer, so that a
 * change of track allocates nothing and the coprocessor's last transfer has
 * ended. */
struct sm1_pcm {
    union sm1_packet *packet; /* in `storage`, on a cache line */
    struct sm1_image image;
    struct sm1_section sections[2];
    struct sm1_lane lanes[2][4];
    uint32_t *words; /* the asset */
    uint8_t stash[SM1_FRAMES * 6];
    uint8_t storage[sizeof(union sm1_packet) + 31];
};

/* One more holder: the block, or NULL when memory runs out. Any task that may
 * allocate. */
struct sm1_pcm *sm1_pcm_hold(void);
/* Any task outside an interrupt. */
void sm1_pcm_release(void);

uint32_t sm1_advance_noise(uint32_t seed, uint32_t steps);
uint32_t decoder_sm1_controller(const void *next);
int decoder_sm1_stream(uint32_t id);
uint32_t sm1_init_image(const void *next);
uint32_t sm1_decode_image(const void *next);
#endif
