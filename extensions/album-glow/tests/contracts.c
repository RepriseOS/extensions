/* SPDX-License-Identifier: GPL-3.0-only */

/* The colours of the glow, its painting and its share in the reflections. */

#include "glow.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 128, DARK = 0x18e3, LIGHT = 0xffff, TINT = 51, LOW_TINT = 26 };

static const int FULL[3] = {31, 63, 31}, SHIFT[3] = {11, 5, 0};

static uint16_t cover[SIDE * SIDE];
static struct glow_shape shape;
static struct glow_map map;

static int channel(unsigned pixel, int c)
{
    return (int)(pixel >> SHIFT[c]) & FULL[c];
}

static void fill(uint16_t left, uint16_t right)
{
    for (int i = 0; i < SIDE * SIDE; i++)
        cover[i] = i % SIDE < SIDE / 2 ? left : right;
}

static struct glow_colors colors;

static const uint8_t *pick(int width, int height)
{
    glow_pick(cover, width, height, SIDE, &colors);
    return colors.main;
}

static int luma(const uint8_t rgb[3])
{
    return (54 * rgb[0] + 183 * rgb[1] + 19 * rgb[2]) >> 8;
}

static void test_pick(void)
{
    fill(0xf800, 0xf800);
    const uint8_t *rgb = pick(SIDE, SIDE);
    assert(rgb[0] == 255 && !rgb[1] && !rgb[2]);
    /* Blue and orange give one of the two, not their brown. */
    fill(0x001f, 0xfb80);
    pick(SIDE, SIDE);
    assert(abs(rgb[0] - rgb[2]) > 200);
    fill(0, 0);
    pick(SIDE, SIDE);
    assert(!rgb[0] && !rgb[1] && !rgb[2]);
    fill(0, 0xffff);
    pick(SIDE, SIDE);
    assert(rgb[0] == rgb[1] && rgb[1] == rgb[2] && rgb[0] > 100 && rgb[0] < 155);
    /* A cover in the left part of a wider picture. */
    fill(0x001f, 0xf800);
    pick(SIDE / 2, SIDE / 4);
    assert(!rgb[0] && !rgb[1] && rgb[2] == 255);
}

/* Each zone has the colour of its place on the cover. */
static void test_zones(void)
{
    fill(0x001f, 0xf800);
    pick(SIDE, SIDE);
    for (int i = 0; i < GLOW_ZONES; i++) {
        int late = i >= GLOW_ZONES / 2;
        const uint8_t *top = colors.edge[GLOW_TOP][i];
        const uint8_t *bottom = colors.edge[GLOW_BOTTOM][i];
        assert(late ? top[0] > top[2] + 60 : top[2] > top[0] + 60);
        assert(!memcmp(top, bottom, 3));
        assert(colors.edge[GLOW_LEFT][i][2] > colors.edge[GLOW_LEFT][i][0] + 60);
        assert(colors.edge[GLOW_RIGHT][i][0] > colors.edge[GLOW_RIGHT][i][2] + 60);
    }
    /* Black edges take the main colour. */
    for (int i = 0; i < SIDE * SIDE; i++) {
        int x = i % SIDE - SIDE / 2, y = i / SIDE - SIDE / 2;
        cover[i] = x * x + y * y < 20 * 20 ? 0xf81f : 0;
    }
    pick(SIDE, SIDE);
    for (int i = 0; i < GLOW_EDGES * GLOW_ZONES; i++) {
        const uint8_t *rgb = colors.edge[i / GLOW_ZONES][i % GLOW_ZONES];
        assert(rgb[0] > rgb[1] + 60 && rgb[2] > rgb[1] + 60);
    }
}

/* The light is not as bright as the edge it comes from. */
static void test_apart(void)
{
    for (int i = 0; i < 16 * 16 * 16; i++) {
        uint8_t rgb[3] = {(uint8_t)(i / 256 * 17), (uint8_t)(i / 16 % 16 * 17),
                          (uint8_t)(i % 16 * 17)};
        uint16_t pixel = (uint16_t)(rgb[0] >> 3 << 11 | rgb[1] >> 2 << 5 | rgb[2] >> 3);
        fill(pixel, pixel);
        pick(SIDE, SIDE);
        int edge = luma(rgb), light = luma(colors.edge[GLOW_TOP][0]);
        assert(edge < 24 || light * 10 < edge * 8 || light * 10 > edge * 15);
    }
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

static const struct glow_light lights[] = {
    {120, 60, 200, 180, 90, 60, 30, 200, 40, 256},
    {10, 36, 146, 150, 120, 80, 80, 175, 42, 256},
    {96, 40, 224, 130, 240, 70, 96, 190, 65, 0},
    {0, 0, 320, 240, 1, 1, 1, 255, 20, 128},
    {150, 101, 151, 102, 3, 3, 3, 255, 1, 256},
};

enum { LIGHTS = sizeof lights / sizeof *lights };

/* The light is full at the cover and gone at the end of its reach, which is different
 * on each side. The zones share each place. */
static void test_shape(void)
{
    glow_make_shape(&shape, &lights[0]);
    const uint8_t *across = shape.across, *down = shape.down;
    /* Column i is at 8 * i + 2, row i at 8 * i + 1. */
    assert(across[15] == 200 && across[24] == 200);
    assert(across[11] > 80 && across[11] < 110 && across[4] && !across[3]);
    assert(across[35] && !across[36]);
    assert(down[8] == 255 && down[22] == 255 && down[1] && !down[0]);
    assert(down[26] && !down[27]);
    for (int i = 1; i < GLOW_COLUMNS; i++)
        assert(i <= 15 ? across[i] >= across[i - 1]
                       : i < 26 || across[i] <= across[i - 1]);
    for (int l = 0; l < LIGHTS; l++) {
        glow_make_shape(&shape, &lights[l]);
        for (int row = 0; row < GLOW_ROWS; row++) {
            int y = row * GLOW_STEP + 1;
            int first = lights[l].top, last = lights[l].bottom;
            int share = y <= first  ? 0
                        : y >= last ? 256
                                    : (y - first) * 256 / (last - first);
            assert(shape.lower[row] == share);
        }
        for (int i = 0; i < GLOW_COLUMNS + GLOW_ROWS; i++) {
            const uint16_t *parts = i < GLOW_COLUMNS
                                        ? shape.column_zones[i]
                                        : shape.row_zones[i - GLOW_COLUMNS];
            int sum = 0;
            for (int z = 0; z < GLOW_ZONES; z++)
                sum += parts[z];
            assert(sum == 256);
        }
        assert(shape.column_zones[0][0] >= shape.column_zones[0][GLOW_ZONES - 1]);
    }
}

static void random_colors(void)
{
    for (int i = 0; i < GLOW_EDGES * GLOW_ZONES; i++) {
        uint8_t rgb[3] = {(uint8_t)rand(), (uint8_t)rand(), (uint8_t)rand()};
        glow_peak(rgb, colors.edge[i / GLOW_ZONES][i % GLOW_ZONES]);
    }
}

static double at_point(int row, int column, int c)
{
    static const int at[3] = {11, 21, 0};
    return (map.points[row][column] >> at[c] & (c == 1 ? 0xff : 0x7f)) / 4.0;
}

/* Paints with a border around the picture and looks for changes in it. */
static void test_paint(void)
{
    enum { BORDER = 2 * GLOW_WIDTH, ALL = GLOW_WIDTH * GLOW_HEIGHT };

    static _Alignas(uint32_t) uint16_t all[ALL + 2 * BORDER];
    uint16_t *picture = all + BORDER;
    for (int round = 0; round < 40; round++) {
        const struct glow_light *light = &lights[round % LIGHTS];
        uint16_t background = round % 3 ? DARK : (uint16_t)(rand() & 0x39e7);
        random_colors();
        for (int i = 0; i < ALL + 2 * BORDER; i++)
            all[i] = background;
        glow_make_shape(&shape, light);
        glow_make_map(&map, light, &shape, background, &colors);
        glow_paint(picture, &map);
        for (int i = 0; i < BORDER; i++)
            assert(all[i] == background && picture[ALL + i] == background);
        /* A point is between the background and the strongest light. */
        for (int i = 0; i < GLOW_ROWS * GLOW_COLUMNS; i++)
            for (int c = 0; c < 3; c++) {
                int row = i / GLOW_COLUMNS, column = i % GLOW_COLUMNS;
                double value = at_point(row, column, c);
                double strength = shape.across[column] * shape.down[row] / 65025.0;
                double most = channel(background, c), least = most;
                double low = fmin(least, 40 * FULL[c] / 255.0);
                for (int z = 0; z < GLOW_EDGES * GLOW_ZONES; z++) {
                    double zone = colors.edge[z / GLOW_ZONES][z % GLOW_ZONES][c] *
                                  FULL[c] / 255.0;
                    double lit = channel(background, c) +
                                 (zone - channel(background, c)) * strength;
                    most = fmax(most, lit);
                    least = fmin(least, lit);
                }
                assert(value <= most + 0.4 && value >= fmax(least, low) - 0.4);
            }
        /* Over 2 by 4 pixels the picture has the colour between the points. */
        for (int y = 0; y < GLOW_HEIGHT; y += 4)
            for (int x = 0; x < GLOW_WIDTH; x += 4)
                for (int c = 0; c < 3; c++) {
                    double sum = 0, wanted = 0;
                    for (int i = 0; i < 16; i++)
                        sum +=
                            channel(picture[(y + i / 4) * GLOW_WIDTH + x + i % 4], c);
                    double low = (y % 8 / 2 + 0.5) / 4, late = x % 8 / 8.0;
                    for (int i = 0; i < 4; i++)
                        wanted += at_point(y / 8 + i / 2, x / 8 + i % 2, c) *
                                  (i / 2 ? low : 1 - low) * (i % 2 ? late : 1 - late);
                    assert(fabs(sum / 16 - wanted) < 0.2);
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
        glow_make_even_map(&map, background, peak);
        uint32_t light = 0, plain = glow_sum(background), share[2];
        for (int p = 0; p < 8; p++)
            light += map.points[p][p];
        uint32_t lit = glow_part(light, (uint32_t)part);
        uint32_t less = glow_part(plain, (uint32_t)part);
        share[0] = lit - less;
        share[1] = (lit >> 16 | lit << 16) - (less >> 16 | less << 16);
        unsigned pixel[2];
        for (int p = 0; p < 2; p++) {
            unsigned seen = i % 5 == 0 ? 0 : i % 5 == 1 ? 0xffff : (unsigned)rand();
            pixel[p] = 0;
            for (int c = 0; c < 3; c++)
                pixel[p] |= (unsigned)(channel(seen, c) * (1 - real) +
                                       channel(background, c) * real)
                            << SHIFT[c];
        }
        int order = rand() % 2;
        uint32_t sum = (pixel[0] | pixel[1] << 16) + share[order];
        for (int p = 0; p < 2; p++) {
            for (int c = 0; c < 3; c++) {
                int before = channel(pixel[p], c), behind = channel(background, c);
                int after = channel(sum >> 16 * p & 0xffff, c);
                double most = (at_point(0, 0, c) - behind) * part / GLOW_PARTS;
                assert(after - before >= fmin(most, 0) - 1);
                assert(after - before <= fmax(most, 0) + 1);
            }
        }
        /* On the usual backgrounds the glow reaches its strength. */
        uint32_t full = background * 0x10001u + share[0];
        for (int c = 0; (background == LIGHT || background == DARK) && c < 3; c++) {
            int behind = channel(background, c);
            double most = (at_point(0, 0, c) - behind) * part / GLOW_PARTS;
            for (int p = 0; p < 2 && (background == LIGHT || most > 0); p++)
                assert(fabs(channel(full >> 16 * p & 0xffff, c) - behind - most) <=
                       1.6);
        }
    }
}

int main(void)
{
    test_pick();
    test_zones();
    test_apart();
    test_contrast();
    test_peak();
    test_shape();
    test_paint();
    test_tint();
    test_share();
    return 0;
}
