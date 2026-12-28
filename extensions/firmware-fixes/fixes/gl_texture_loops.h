/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* What `soften` in shared/cover_ground.h got last. */
extern int gl_soft_textures;

/* gl_nearest_loop and gl_bilinear_loop, or gl_soft_loop for soft pictures. */
void gl_near_loop(void *tile, void *varyings, const void *coverage);
void gl_linear_loop(void *tile, void *varyings, const void *coverage);
