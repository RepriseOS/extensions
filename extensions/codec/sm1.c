/* SPDX-License-Identifier: GPL-3.0-only */
#include "sm1.h"
#include "osos-2.0.5.h"
#include "decode.h"
#include "rv_api.h"
#include "sm1_image.h"
#include "pcm24.inc"

static const struct sm1_section sections[] = {
    {0, 0, 0, sizeof init_words / 4, init_lanes},
    {0, 1, 0, sizeof decode_words / 4, decode_lanes},
};
static const struct sm1_image image = {2, sections};
static const struct sm1_image *selected_image;
_Static_assert(sizeof(struct sm1_lane) == 16 && sizeof(struct sm1_section) == 12,
               "Apple SM1 image records");

static uint32_t loading_id = UINT32_MAX;

uint32_t sm1_init_image(const void *next)
{
    /* MeCCA's configure stores the actual stream id at singleton + 0x18.
     * The queued next track may already have an open parser here. */
    const volatile uint32_t *id = (const volatile uint32_t *)(ADDR_MeCCADecoder_instance + MeCCADecoder_stream_id);
    uint32_t stream = *id;
    loading_id = UINT32_MAX;
    if (decoder_sm1_stream(stream)) {
        selected_image = decoder_native_image();
        if (!selected_image)
            selected_image = &image;
        loading_id = stream;
        return (uint32_t)(uintptr_t)selected_image;
    }
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

uint32_t sm1_decode_image(const void *next)
{
    uint32_t id = *(const volatile uint32_t *)(ADDR_MeCCADecoder_instance + MeCCADecoder_stream_id);
    if (loading_id == id && decoder_sm1_stream(id)) {
        loading_id = UINT32_MAX;
        return (uint32_t)(uintptr_t)selected_image;
    }
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

/* Advance the same two LCG steps per dithered sample as the SM1 kernel. */
uint32_t sm1_advance_noise(uint32_t seed, uint32_t steps)
{
    uint32_t a = 1664525u, c = 1013904223u;
    while (steps) {
        if (steps & 1)
            seed = seed * a + c;
        c *= a + 1;
        a *= a;
        steps >>= 1;
    }
    return seed;
}
