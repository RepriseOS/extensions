/* SPDX-License-Identifier: GPL-3.0-only */

#include "pixel.h"
#include "style.h"

void color_mix(uint8_t out[4], const uint8_t *from, const uint8_t *to, unsigned weight)
{
    for (unsigned i = 0; i < 3; i++)
        out[i] = (uint8_t)div255(from[i] * (255 - weight) + to[i] * weight + 127);
    out[3] = 255;
}
