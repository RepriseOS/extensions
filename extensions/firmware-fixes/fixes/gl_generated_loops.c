/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's GL compiles a loop for the drawing settings in use, once per GL
 * context, and keeps it in the context. The compiled loops keep their values
 * in memory and work out each pixel's bit on its own. This knows some of them
 * by their size and a hash of their code. It puts a jump to a faster loop with
 * the same result over their first two words, before the CPU caches are
 * flushed for the new code. Any other loop runs as compiled.
 *
 * The code does not depend on its address, so the jump keeps working when the
 * context moves its loops together. */

#include "../fix.h"
#include "osos-2.0.5.h"

void gl_lit_texture_loop(void);
void gl_blended_picture_loop(void);
void gl_blended_mask_loop(void);

static const struct known_loop {
    uint32_t size, hash;
    const void *faster;
} known[] = {
    /* which pixels lie between the edges of a triangle */
    {212, 0x37ece9f4, GLTile_CoverSpans},
    /* the same with a depth test that writes the nearer depth */
    {300, 0x359dd681, GLTile_TestDepthSpans},
    /* the pixels of a grey texture with bilinear filtering times a colour */
    {924, 0xc9336c37, gl_lit_texture_loop},
    /* an RGBA picture with bilinear filtering times a colour, blended */
    {1544, 0x8142799f, gl_blended_picture_loop},
    /* a colour with its alpha from a one-byte texture, blended */
    {960, 0xabad6d39, gl_blended_mask_loop},
};

/* FNV-1a over words */
static uint32_t hash_of(const uint32_t *code, uint32_t size)
{
    uint32_t hash = 0x811c9dc5;
    for (uint32_t i = 0; i < size / 4; i++)
        hash = (hash ^ code[i]) * 0x01000193;
    return hash;
}

static void on_flush(void *cache, uint32_t *code, uint32_t size, const void *next)
{
    for (unsigned i = 0; i < RV_COUNT(known); i++) {
        if (known[i].size != size || known[i].hash != hash_of(code, size))
            continue;
        code[0] = 0xe51ff004; /* ldr pc, next word */
        code[1] = (uint32_t)known[i].faster;
        break;
    }
    rv_hook_next(next, (uint32_t)cache, (uint32_t)code, size, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_GLShaderGenerator_Finish_FlushCode_call, on_flush),
};

const struct fix gl_generated_loops = FIX(hooks);
