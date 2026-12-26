/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* Whether the pictures drawn with the nearest texel get the average of two. */
extern int gl_soft_textures;

/* gl_nearest_loop, or gl_soft_loop for soft pictures. */
void gl_near_loop(void *tile, void *varyings, const void *coverage);
