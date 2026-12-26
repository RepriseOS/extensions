/* SPDX-License-Identifier: GPL-3.0-only */

/* Hands Apple's GL the loops in gl_texture_loops.S and gl_soft_texture.S. Apple
 * registers its fixed loops from these two words when it builds the first screen,
 * which is after extensions start. */

#include "gl_texture_loops.h"
#include "../fix.h"

void gl_bilinear_loop(void *tile, void *varyings, const void *coverage);
void gl_nearest_loop(void *tile, void *varyings, const void *coverage);
void gl_soft_loop(void *tile, void *varyings, const void *coverage, int down);

int gl_soft_textures;

void gl_near_loop(void *tile, void *varyings, const void *coverage)
{
    if (gl_soft_textures)
        gl_soft_loop(tile, varyings, coverage, gl_soft_textures);
    else
        gl_nearest_loop(tile, varyings, coverage);
}

void gl_linear_loop(void *tile, void *varyings, const void *coverage)
{
    if (gl_soft_textures)
        gl_soft_loop(tile, varyings, coverage, gl_soft_textures);
    else
        gl_bilinear_loop(tile, varyings, coverage);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_GLTile_DrawBilinear_literal, gl_linear_loop),
    RV_HOOK_POINTER(RV_SITE_GLTile_DrawNearest_literal, gl_near_loop),
};

const struct fix gl_texture_loops = FIX(hooks);
