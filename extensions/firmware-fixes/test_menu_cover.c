/* SPDX-License-Identifier: GPL-3.0-only */

/* The menu cover's loops against one pixel at a time. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fixes/menu_cover_loops.c"

enum { WIDTH = 46, HEIGHT = 7 };

static uint32_t seed = 1;

static uint32_t noise(void)
{
    seed = seed * 1664525 + 1013904223;
    return seed >> 8 ^ seed << 13;
}

static uint32_t mean_1(uint32_t a, uint32_t b)
{
    return (a & b) + (((a ^ b) & 0xf7de) >> 1);
}

static uint32_t mix_1(uint32_t a, uint32_t b, int other)
{
    return other ? mean_1(b, mean_1(a, b)) : mean_1(a, mean_1(a, b));
}

static uint32_t blended(const uint16_t *in, int width, int height, int x, int y,
                        enum cover_step step, int other)
{
    const uint16_t *at = in + y * width + x;
    if (step == STEP_RIGHT)
        return x == width - 1 ? *at : mix_1(at[0], at[1], other);
    if (y == height - 1)
        return step == STEP_DOWN ? *at
                                 : blended(in, width, height, x, y - 1, step, other);
    if (step == STEP_DOWN)
        return mix_1(at[0], at[width], other);
    if (x == width - 1)
        return mean_1(at[0], at[width]);
    return step == STEP_DOWN_RIGHT ? mix_1(at[0], at[width + 1], other)
                                   : mix_1(at[1], at[width], other);
}

static void test_blend(int width, int height)
{
    static _Alignas(4) uint16_t in[WIDTH * HEIGHT], out[WIDTH * HEIGHT + 1];
    for (int step = STEP_RIGHT; step <= STEP_DOWN_RIGHT; step++)
        for (int other = 0; other < 2; other++)
            for (int same = 0; same < 2; same++) {
                for (int i = 0; i < width * height; i++)
                    out[i] = in[i] = (uint16_t)noise();
                out[width * height] = 0x1234;
                assert(cover_blend(same ? out : in, out, width, height,
                                   (enum cover_step)step, other));
                for (int i = 0; i < width * height; i++)
                    assert(out[i] == blended(in, width, height, i % width, i / width,
                                             (enum cover_step)step, other));
                assert(out[width * height] == 0x1234);
            }
}

static void check_yuv(int width, int height, const uint32_t *rgb, const uint8_t *y,
                      const uint8_t *u, const uint8_t *v)
{
    int stride = (width + 3) & ~3, color = (width / 2 + 3) & ~3;
    for (int i = 0; i < width * height; i++) {
        int column = i % width, row = i / width;
        int r = rgb[i] >> 16 & 255, g = rgb[i] >> 8 & 255, b = rgb[i] & 255;
        assert(y[row * stride + column] ==
               ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
        if (row & 1 || !(column & 1))
            continue;
        int at = row / 2 * color + column / 2;
        assert(u[at] == ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
        assert(v[at] == ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
    }
}

static void test_yuv(int width, int height)
{
    static uint32_t wide[WIDTH * HEIGHT], rgb[WIDTH * HEIGHT];
    static _Alignas(4) uint16_t narrow[WIDTH * HEIGHT];
    static _Alignas(4) uint8_t y[(WIDTH + 3) * HEIGHT], u[WIDTH * HEIGHT],
        v[WIDTH * HEIGHT];
    for (int i = 0; i < width * height; i++) {
        uint32_t p = narrow[i] = (uint16_t)noise();
        uint32_t r = p >> 11, g = p >> 5 & 63, b = p & 31;
        rgb[i] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
        wide[i] = noise();
    }
    assert(cover_yuv_565(width, height, narrow, y, u, v));
    check_yuv(width, height, rgb, y, u, v);
    assert(cover_yuv_8888(width, height, wide, y, u, v));
    check_yuv(width, height, wide, y, u, v);
}

int main(void)
{
    _Alignas(4) uint16_t pixels[16] = {0};
    assert(!cover_blend(pixels, pixels, 5, 2, STEP_RIGHT, 0));
    assert(!cover_blend(pixels, pixels, 4, 1, STEP_DOWN, 0));
    assert(!cover_blend(pixels + 1, pixels, 4, 2, STEP_RIGHT, 0));
    for (int round = 0; round < 50; round++)
        for (int width = 2; width <= WIDTH; width += 2) {
            if (width >= 4)
                test_blend(width, 2 + round % (HEIGHT - 1));
            test_yuv(width, 1 + round % HEIGHT);
        }
    puts("menu cover: OK");
    return 0;
}
