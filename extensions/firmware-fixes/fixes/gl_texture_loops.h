/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* How far the lower texel lies below the upper one where each pixel gets the average of
 * two, in 1/512 texel up to SOFTEST. 0 for the nearest texel alone. */
enum {
    SOFTEST = 0x100, /* half a texel */
};

extern int gl_soft_textures;

/* gl_nearest_loop and gl_bilinear_loop, or gl_soft_loop for soft pictures. */
void gl_near_loop(void *tile, void *varyings, const void *coverage);
void gl_linear_loop(void *tile, void *varyings, const void *coverage);
