/* SPDX-License-Identifier: GPL-3.0-only */

/* The colour of the glow, its painting and its share in the reflections. */

#include "glow.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 128, DARK = 0x18e3, LIGHT = 0xffff, TINT = 51, LOW_TINT = 26 };

static const int FULL[3] = {31, 63, 31}, SHIFT[3] = {11, 5, 0};

static uint16_t cover[SIDE * SIDE];
static struct glow_shape shape;
static struct glow_ramp ramp;

static int channel(unsigned pixel, int c)
{
    return (int)(pixel >> SHIFT[c]) & FULL[c];
}

static void fill(uint16_t left, uint16_t right)
{
    for (int i = 0; i < SIDE * SIDE; i++)
        cover[i] = i % SIDE < SIDE / 2 ? left : right;
}

static void pick(uint8_t rgb[3])
{
    glow_pick(cover, SIDE, SIDE, SIDE, rgb);
}

static void test_pick(void)
{
    uint8_t rgb[3];
    fill(0xf800, 0xf800);
    pick(rgb);
    assert(rgb[0] == 255 && !rgb[1] && !rgb[2]);
    /* Blue and orange give one of the two, not their brown. */
    fill(0x001f, 0xfb80);
    pick(rgb);
    assert(abs(rgb[0] - rgb[2]) > 200);
    fill(0, 0);
    pick(rgb);
    assert(!rgb[0] && !rgb[1] && !rgb[2]);
    fill(0, 0xffff);
    pick(rgb);
    assert(rgb[0] == rgb[1] && rgb[1] == rgb[2] && rgb[0] > 100 && rgb[0] < 155);
    /* A cover in the left part of a wider picture. */
    fill(0x001f, 0xf800);
    glow_pick(cover, SIDE / 2, SIDE / 4, SIDE, rgb);
    assert(!rgb[0] && !rgb[1] && rgb[2] == 255);
}

static void test_peak(void)
{
    static const uint8_t red[3] = {200, 0, 0}, white[3] = {255, 255, 255},
                         black[3] = {0, 0, 0};
    uint8_t peak[3], low[3];
    glow_peak(red, peak);
    assert(peak[0] > 150 && !peak[1] && !peak[2]);
    glow_peak(white, peak);
    glow_peak(black, low);
    assert(peak[0] > low[0] + 20);
}

static double linear(int value)
{
    double part = value / 255.0;
    return part <= 0.04045 ? part / 12.92 : pow((part + 0.055) / 1.055, 2.4);
}

static double brightness(const uint8_t rgb[3])
{
    return 0.2126 * linear(rgb[0]) + 0.7152 * linear(rgb[1]) + 0.0722 * linear(rgb[2]);
}

/* White text on the strongest dark glow, black text on the strongest light one. */
static void test_contrast(void)
{
    for (int i = 0; i < 16 * 16 * 16; i++) {
        uint8_t rgb[3] = {(uint8_t)(i / 256 * 17), (uint8_t)(i / 16 % 16 * 17),
                          (uint8_t)(i % 16 * 17)};
        uint8_t peak[3];
        glow_peak(rgb, peak);
        assert(1.05 / (brightness(peak) + 0.05) >= 4.5);
        /* The strongest channel of a colour stays the strongest. */
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++)
                assert(rgb[a] < rgb[b] + 120 || peak[a] > peak[b] + 20);
        glow_tint(rgb, LIGHT, TINT, peak);
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++)
                assert(rgb[a] < rgb[b] + 120 || peak[a] > peak[b]);
        assert((brightness(peak) + 0.05) / 0.05 >= 4.5);
    }
}

/* The light is full at the cover, about half at a third of its reach and gone at the
 * end of it. The reach is different on each side. */
static void test_shape(void)
{
    static const struct glow_light light = {120, 60, 200, 180, 90, 60, 30, 200};
    glow_make_shape(&shape, &light);
    const uint8_t *across = shape.across, *down = shape.down;
    /* Cell i has its middle at 4 * i + 2. */
    assert(across[30] == 200 && across[49] == 200 && shape.most == 200);
    assert(across[22] > 80 && across[22] < 100 && across[57] == across[22]);
    assert(across[8] && !across[7] && across[71] && !across[72]);
    assert(down[60] == 255 && down[180] == 255);
    assert(down[40] > 100 && down[40] < 128 && down[190] == down[40]);
    assert(down[2] && !down[0] && down[208] && !down[210]);
    for (int i = 1; i < GLOW_CELLS; i++)
        assert(i <= 30 ? across[i] >= across[i - 1]
                       : i < 50 || across[i] <= across[i - 1]);
    for (int i = 0; i < GLOW_CELLS; i++)
        assert(!across[i] || (i >= shape.from && i < shape.to));
    for (int y = 0; y < GLOW_HEIGHT; y++)
        assert(!down[y] || (y >= shape.top && y < shape.bottom));
    assert(shape.from % 2 == 0 && shape.to % 2 == 0);
    static const struct glow_light odd = {100, 60, 204, 181, 2, 60, 30, 255};
    glow_make_shape(&shape, &odd); /* an odd number of cells */
    for (int i = 0; i < GLOW_CELLS; i++)
        assert(!shape.across[i] || (i >= shape.from && i < shape.to));
}

/* Over 4 by 4 pixels each strength has its exact colour on average. */
static void test_ramp(void)
{
    static const uint8_t peak[3] = {168, 20, 90};
    glow_make_ramp(&ramp, DARK, peak, GLOW_LEVELS);
    for (int level = 1; level < GLOW_LEVELS; level++)
        for (int c = 0; c < 3; c++) {
            double sum = 0, behind = channel(DARK, c);
            for (int i = 0; i < 16; i++)
                sum += channel(ramp.pixels[i / 8][level][i / 4 % 2][i % 4], c);
            double wanted = behind + (peak[c] * FULL[c] / 255.0 - behind) * level / 63;
            assert(fabs(sum / 16 - wanted) < 0.15);
        }
}

/* Paints with a border around the picture and looks for changes in it. */
static void test_paint(void)
{
    enum { BORDER = 2 * GLOW_WIDTH, ALL = GLOW_WIDTH * GLOW_HEIGHT };
    static const struct glow_light lights[] = {
        {10, 36, 146, 150, 120, 80, 80, 175},
        {96, 40, 224, 130, 400, 400, 96, 170},
        {0, 0, 320, 240, 1, 1, 1, 255},
        {150, 101, 151, 102, 3, 3, 3, 255},
    };
    static _Alignas(uint32_t) uint16_t all[ALL + 2 * BORDER];
    uint16_t *picture = all + BORDER;
    static const uint8_t peak[3] = {168, 20, 90};
    for (unsigned l = 0; l < sizeof lights / sizeof *lights; l++) {
        for (int i = 0; i < ALL + 2 * BORDER; i++)
            all[i] = DARK;
        glow_make_shape(&shape, &lights[l]);
        glow_make_ramp(&ramp, DARK, peak, (shape.most * 255 >> 10) + 1);
        glow_paint(picture, &shape, &ramp);
        for (int i = 0; i < BORDER; i++)
            assert(all[i] == DARK && picture[ALL + i] == DARK);
        for (int i = 0; i < ALL; i++) {
            int strength = shape.across[i % GLOW_WIDTH / GLOW_CELL] *
                           shape.down[i / GLOW_WIDTH & ~1];
            assert(strength >> 10 || picture[i] == DARK);
            /* Each channel lies between the background and the peak. */
            for (int c = 0; c < 3; c++) {
                double behind = channel(DARK, c), full = peak[c] * FULL[c] / 255.0;
                double wanted = behind + (full - behind) * (strength >> 10) / 63;
                assert(fabs(channel(picture[i], c) - wanted) <= 1.6);
            }
        }
    }
}

/* A grey stays grey, and the picture gets the tint in each pixel and nothing outside. */
static void test_tint(void)
{
    enum { BORDER = 2 * GLOW_WIDTH, ALL = GLOW_WIDTH * GLOW_HEIGHT };

    static _Alignas(uint32_t) uint16_t all[ALL + 2 * BORDER];
    uint8_t tint[3];
    for (int grey = 0; grey < 256; grey++) {
        uint8_t rgb[3] = {(uint8_t)grey, (uint8_t)grey, (uint8_t)grey};
        for (int step = 16; step < 32; step++)
            for (int i = 0; i < 4; i++) {
                /* Both greens that a grey background can have. */
                int green = step * 2 + i % 2;
                glow_tint(rgb, (uint16_t)(step << 11 | green << 5 | step),
                          i < 2 ? TINT : LOW_TINT, tint);
                assert(tint[0] == tint[1] && tint[1] == tint[2]);
                assert(step < 31 || tint[0] > 220);
            }
    }
    static const uint8_t red[3] = {200, 0, 0};
    glow_tint(red, LIGHT, TINT, tint);
    glow_fill(all + BORDER, tint);
    for (int i = 0; i < BORDER; i++)
        assert(!all[i] && !all[BORDER + ALL + i]);
    for (int i = 0; i < ALL; i++)
        for (int c = 0; c < 3; c++)
            assert(channel(all[BORDER + i], c) == tint[c] * (FULL[c] + 1) / 256);
}

/* A reflection is cover * (1 - part) + background * part. With the share added no
 * channel leaves its range, so that both pixels of a word stay right. */
static void test_share(void)
{
    static struct glow_share share;
    srand(1);
    for (int i = 0; i < 40000; i++) {
        uint16_t background = i % 4 == 0   ? LIGHT
                              : i % 4 == 1 ? DARK
                                           : (uint16_t)(rand() & 0xffff);
        uint8_t rgb[3] = {(uint8_t)rand(), (uint8_t)rand(), (uint8_t)rand()}, peak[3];
        if (i % 3 == 0)
            rgb[i % 5 % 3] = 0;
        if (glow_is_dark(background))
            glow_peak(rgb, peak);
        else
            glow_tint(rgb, background, i % 2 ? TINT : LOW_TINT, peak);
        int part = 16 + i % 17;
        /* The part of a row is not exact. */
        double real = fmin(1, (part + (rand() % 100 - 50) / 100.0) / GLOW_PARTS);
        glow_make_share(&share, background, peak, part, GLOW_SHARES);
        unsigned pixel[2];
        for (int p = 0; p < 2; p++) {
            unsigned seen = i % 5 == 0 ? 0 : i % 5 == 1 ? 0xffff : (unsigned)rand();
            pixel[p] = 0;
            for (int c = 0; c < 3; c++)
                pixel[p] |= (unsigned)(channel(seen, c) * (1 - real) +
                                       channel(background, c) * real)
                            << SHIFT[c];
        }
        int level = rand() % GLOW_SHARES, order = rand() % 2;
        uint32_t sum = (pixel[0] | pixel[1] << 16) + share.pair[level][order];
        for (int p = 0; p < 2; p++) {
            for (int c = 0; c < 3; c++) {
                int before = channel(pixel[p], c), behind = channel(background, c);
                int after = channel(sum >> 16 * p & 0xffff, c);
                double most = (peak[c] * FULL[c] / 255.0 - behind) * part / GLOW_PARTS *
                              level / (GLOW_SHARES - 1);
                assert(after - before >= fmin(most, 0) - 1);
                assert(after - before <= fmax(most, 0) + 1);
            }
        }
        assert(!share.pair[0][0] && !share.pair[0][1]);
        /* On the usual backgrounds the glow reaches its strength. */
        uint32_t full = background * 0x10001u + share.pair[GLOW_SHARES - 1][0];
        for (int c = 0; (background == LIGHT || background == DARK) && c < 3; c++) {
            int behind = channel(background, c);
            double most = (peak[c] * FULL[c] / 255.0 - behind) * part / GLOW_PARTS;
            for (int p = 0; p < 2 && (background == LIGHT || most > 0); p++)
                assert(fabs(channel(full >> 16 * p & 0xffff, c) - behind - most) <=
                       1.6);
        }
    }
}

int main(void)
{
    test_pick();
    test_contrast();
    test_peak();
    test_shape();
    test_ramp();
    test_paint();
    test_tint();
    test_share();
    return 0;
}
