/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* Where the second pixel of a blend lies. */
enum cover_step { STEP_RIGHT, STEP_DOWN_LEFT, STEP_DOWN, STEP_DOWN_RIGHT };

/* Blends each pixel of a 16-bit picture with a neighbour, three parts to one.
 * `other` gives the three parts to the second pixel. The pictures have the same
 * size and may be the same one. Returns 0 without drawing when it does not
 * handle the picture. */
int cover_blend(const uint16_t *from, uint16_t *to, int width, int height,
                enum cover_step step, int other);

/* Converts a 16-bit picture to planar YUV 4:2:0. Returns 0 without drawing when
 * it does not handle the picture. It takes 2.5 KB of stack. */
int cover_yuv_565(int width, int height, const uint16_t *pixels, uint8_t *y, uint8_t *u,
                  uint8_t *v);
/* The same for a 32-bit picture, without the stack. */
int cover_yuv_8888(int width, int height, const uint32_t *pixels, uint8_t *y, uint8_t *u,
                   uint8_t *v);
