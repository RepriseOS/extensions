/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

enum { WIDTH = 320, HEIGHT = 240, PIXELS = WIDTH * HEIGHT };

struct run {
    uint16_t color, length;
};

void paint_lights(uint16_t *pixels, unsigned theme);
unsigned pack(const uint16_t *pixels, struct run *runs);
void render(uint16_t *pixels, const struct run *from, const struct run *to,
            unsigned weight);
void render_canvas(uint32_t *dest, const struct run *from, const struct run *to,
                   unsigned weight);
