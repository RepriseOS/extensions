/* SPDX-License-Identifier: GPL-3.0-only */

/* The part of an RGB565 picture behind the box, as 32-bit pixels and back. */

#ifndef COVER_FLOW_QUICK_SCROLL_BLEND_H
#define COVER_FLOW_QUICK_SCROLL_BLEND_H
#include <stdint.h>

/* The picture seen through `glass`. A pixel of the glass has its opacity in the high byte
 * and its colours as they are on black, so none is above the opacity. */
void blend_in(uint32_t *to, const uint32_t *glass, const uint16_t *picture, int width,
              int height);

void blend_out(uint16_t *picture, const uint32_t *from, int width, int height);

#endif
