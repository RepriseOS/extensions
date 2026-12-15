/* SPDX-License-Identifier: GPL-3.0-only */
#include "frames.h"

struct glow {
    int16_t x, y;
    uint8_t radius, color;
};

static const struct glow spots[] = {
    {302, -15, 108, 0}, {311, 17, 38, 1},  {270, 42, 15, 1},
    {10, 52, 40, 2},    {32, 239, 118, 2}, {28, 206, 47, 3},
    {79, 201, 11, 3},   {304, 222, 62, 3}, {73, 250, 48, 2},
};

static const uint8_t palettes[][5][3] = {
    {{121, 34, 75}, {154, 57, 66}, {43, 41, 154}, {99, 50, 152}, {16, 9, 29}},
    {{8, 77, 134}, {5, 135, 147}, {23, 58, 130}, {10, 112, 111}, {5, 16, 27}},
    {{131, 38, 39}, {178, 78, 46}, {135, 32, 53}, {148, 42, 75}, {24, 8, 19}},
    {{45, 37, 132}, {91, 83, 194}, {23, 43, 149}, {65, 72, 179}, {8, 9, 30}},
};

/* Precompute a soft disc with a squared-distance falloff. Only a page change
 * touches these pixels. The ticker reuses the already rendered top strip. */
void paint_lights(uint16_t *pixels, unsigned theme)
{
    const uint8_t (*palette)[3] = palettes[theme];
    const uint8_t *base = palette[4];
    uint16_t color = (base[0] >> 3) << 11 | (base[1] >> 2) << 5 | (base[2] >> 3);
    for (int i = 0; i < 320 * 240; ++i)
        pixels[i] = color;

    for (unsigned i = 0; i < sizeof spots / sizeof *spots; ++i) {
        struct glow s = spots[i];
        if (theme & 1)
            s.x = 319 - s.x;
        const uint8_t *rgb = palette[s.color];
        int r = s.radius;
        int scale = (1 << 22) / (r * r);
        for (int y = s.y - r; y < s.y + r; ++y) {
            if ((unsigned)y >= 240)
                continue;
            int edge = r * r - (y - s.y) * (y - s.y);
            for (int x = s.x - r; x < s.x + r; ++x) {
                int d = edge - (x - s.x) * (x - s.x);
                if ((unsigned)x >= 320 || d <= 0)
                    continue;
                unsigned a = (d * scale) >> 14;
                a = a * a * (768 - 2 * a) >> 16;
                unsigned b = 256 - a;
                uint16_t *p = pixels + y * 320 + x;
                unsigned red = ((*p >> 11) * 8 * b + rgb[0] * a + 1024) >> 11;
                unsigned green = (((*p >> 5) & 63) * 4 * b + rgb[1] * a + 512) >> 10;
                unsigned blue = ((*p & 31) * 8 * b + rgb[2] * a + 1024) >> 11;
                *p = red << 11 | green << 5 | blue;
            }
        }
    }
}

/* The dark background and lettering have long stretches of constant colour.
 * Count first so the cache only holds the runs each page actually needs. */
unsigned pack(const uint16_t *pixels, struct run *runs)
{
    unsigned n = 0;
    for (unsigned i = 0; i < PIXELS;) {
        unsigned start = i;
        uint16_t color = pixels[i++];
        while (i < PIXELS && pixels[i] == color && i - start < 65535)
            i++;
        if (runs)
            runs[n] = (struct run){color, i - start};
        n++;
    }
    return n;
}

/* Five spare bits between RGB565 channels allow one multiply per span. */
static inline unsigned mix(unsigned a, unsigned b, unsigned weight)
{
    const unsigned mask = 0x07e0f81f;
    a = (a | a << 16) & mask;
    b = (b | b << 16) & mask;
    unsigned v = (a + (((b - a) * weight) >> 5)) & mask;
    return (uint16_t)(v | (v >> 16));
}

static inline uint32_t bgra(unsigned v)
{
    return 0xff000000 | ((v & 0xf800) << 8) | ((v & 0x07e0) << 5) | ((v & 31) << 3);
}

static inline void solid(uint16_t *bitmap, uint32_t *canvas, unsigned at, unsigned n,
                         unsigned color)
{
    if (canvas) {
        uint32_t v = bgra(color);
        do
            canvas[at++] = v;
        while (--n);
    } else {
        do
            bitmap[at++] = color;
        while (--n);
    }
}

/* Specialize the same span walk for the native canvas and the RGB565 fallback.
 * Convert each mixed colour once, even when it fills most of a row. */
static inline void blend(uint16_t *bitmap, uint32_t *canvas, const struct run *from,
                         const struct run *to, unsigned weight)
{
    unsigned at = 0;
    if (weight == 32) {
        while (at < PIXELS) {
            solid(bitmap, canvas, at, to->length, to->color);
            at += to->length;
            to++;
        }
        return;
    }
    unsigned left = 0, right = 0, a = 0, b = 0;
    while (at < PIXELS) {
        if (!left) {
            left = from->length;
            a = from++->color;
        }
        if (!right) {
            right = to->length;
            b = to++->color;
        }
        unsigned length = left < right ? left : right;
        solid(bitmap, canvas, at, length, mix(a, b, weight));
        at += length;
        left -= length;
        right -= length;
    }
}

void render(uint16_t *pixels, const struct run *from, const struct run *to,
            unsigned weight)
{
    blend(pixels, 0, from, to, weight);
}

void render_canvas(uint32_t *dest, const struct run *from, const struct run *to,
                   unsigned weight)
{
    blend(0, dest, from, to, weight);
}
