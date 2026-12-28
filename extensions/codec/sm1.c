/* SPDX-License-Identifier: GPL-3.0-only */
#include "sm1.h"
#include "osos-2.0.5.h"
#include "decode.h"
#include "rv_api.h"

enum { SM1_KEEP_MS = 5000, CACHE_LINE_BYTES = 32 };

extern rv_extension_handle codec_self;

/* Under the interrupt lock. */
static struct sm1_pcm *pcm;
static uint32_t holders;
static struct rv_timer *timer; /* UI task */

static const struct sm1_image *selected_image;
_Static_assert(sizeof(struct sm1_lane) == 16 && sizeof(struct sm1_section) == 12,
               "Apple SM1 image records");

static void drop(void *arg)
{
    (void)arg;
    timer = 0;
    struct sm1_pcm *unused = 0;
    uint32_t state = rv_irq_save();
    if (!holders) {
        unused = pcm;
        pcm = 0;
    }
    rv_irq_restore(state);
    if (unused) {
        rv_free(codec_self, unused->words);
        rv_free(codec_self, unused);
    }
}

static void wait_drop(void *arg)
{
    (void)arg;
    rv_timer_cancel(codec_self, &timer);
    timer = rv_timer_start(codec_self, SM1_KEEP_MS, 0, drop, 0);
}

/* The asset holds the words per lane of the init and of the decode program,
 * then the lanes of both (sm1/image.py). It is preloaded, so this reads no
 * disk. */
static struct sm1_pcm *create(void)
{
    uint32_t bytes;
    struct sm1_pcm *p = rv_alloc(codec_self, sizeof *p);
    uint32_t *words = p ? rv_asset_load(codec_self, "pcm24", &bytes) : 0;
    if (!words) {
        rv_free(codec_self, p);
        return 0;
    }
    p->words = words;
    const uint32_t *at = words + 2;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t count = words[pass];
        for (int lane = 0; lane < 4; lane++, at += count)
            p->lanes[pass][lane] = (struct sm1_lane){
                0, lane < 3 ? &p->lanes[pass][lane + 1] : 0, count, at};
        p->sections[pass] =
            (struct sm1_section){0, (uint8_t)pass, 0, count * 4, p->lanes[pass]};
    }
    p->image = (struct sm1_image){2, p->sections};
    p->packet = (union sm1_packet *)(void *)(((uintptr_t)p->storage + CACHE_LINE_BYTES - 1) &
                                             ~(uintptr_t)(CACHE_LINE_BYTES - 1));
    return p;
}

struct sm1_pcm *sm1_pcm_hold(void)
{
    uint32_t state = rv_irq_save();
    holders++;
    struct sm1_pcm *p = pcm;
    rv_irq_restore(state);
    if (p)
        return p;
    struct sm1_pcm *made = create();
    state = rv_irq_save();
    p = pcm;
    if (!p) {
        p = pcm = made;
        made = 0;
    }
    if (!p)
        holders--;
    rv_irq_restore(state);
    if (made) {
        rv_free(codec_self, made->words);
        rv_free(codec_self, made);
    }
    return p;
}

void sm1_pcm_release(void)
{
    uint32_t state = rv_irq_save();
    int last = !--holders;
    rv_irq_restore(state);
    /* With the queue full the block stays until the next release. */
    if (last)
        rv_ui_post(codec_self, wait_drop, 0);
}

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
            selected_image = &pcm->image; /* the decoder holds it */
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
