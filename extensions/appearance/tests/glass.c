/* SPDX-License-Identifier: GPL-3.0-only */

/* The glass over pictures in host memory: a pane changes nothing outside its place,
 * greys stay grey, and text on it is readable over every colour. A bar keeps to its
 * clip, and the selection bar is the same on both sides. */

#include "../glass.c"
#include "../glass_selection.c"
#include "rvt.h"
#include "glass_defaults.inc"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { WIDE = 320, HIGH = 240, STRIDE = 336 };

static const struct glass_look clear_look = {
    {255, 255, 255}, 15, 5, 140, 41, 79, 8, 40, 9, 160, 11, 230, 77, 89};
static const struct glass_look frosted = {
    {255, 255, 255}, 45, 30, 245, 135, 205, 13, 56, 9, 180, 0, 0, 0, 0};
static struct glass_shape shape;
static struct glass_work work;

static double linear(double v)
{
    return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4);
}

static double luminance(uint16_t p)
{
    return .2126 * linear((p >> 11) / 31.) + .7152 * linear((p >> 5 & 63) / 63.) +
           .0722 * linear((p & 31) / 31.);
}

/* Any place and size, also ones that have to be refused. */
static void check_place(void)
{
    static uint16_t was[STRIDE * HIGH];
    for (int i = 0; i < STRIDE * HIGH; i++)
        was[i] = (uint16_t)rand();
    /* Allocated to the last pixel, so that the sanitizer sees one too many. */
    size_t count = STRIDE * HIGH - (STRIDE - WIDE);
    uint16_t *picture = malloc(count * sizeof *picture);
    for (int i = 0; i < 4000; i++) {
        const struct glass_look *look = i & 1 ? &clear_look : &frosted;
        struct glass_rect at = {
            (int16_t)(rand() % 700 - 350), (int16_t)(rand() % 245 - 2),
            (int16_t)(1 + rand() % 330), (int16_t)(1 + rand() % 76)};
        memcpy(picture, was, count * sizeof *picture);
        glass_make_shape(&shape, rand() % (GLASS_RADIUS_MAX + 1), look, i & 2,
                         rand() % (GLASS_SOFTEST + 1));
        glass_draw(picture, WIDE, HIGH, STRIDE, &at, &shape, look, &work);
        struct glass_rect new = glass_changes(&at, look, WIDE, HIGH);
        assert(new.left >= 0 && new.top >= 0 && new.left + new.width <= WIDE &&
               new.top + new.height <= HIGH);
        for (int y = 0; y < HIGH; y++)
            for (int x = 0; x < (y < HIGH - 1 ? STRIDE : WIDE); x++)
                assert(picture[y * STRIDE + x] == was[y * STRIDE + x] ||
                       (x >= new.left && x < new.left + new.width && y >= new.top &&
                        y < new.top + new.height));
    }
    free(picture);
}

static const struct glass_rect pill = {10, 196, 300, 31};
static uint16_t screen[WIDE * HIGH];

static void draw_on(uint16_t color, const struct glass_look *look, int light_text)
{
    for (int i = 0; i < WIDE * HIGH; i++)
        screen[i] = color;
    glass_make_shape(&shape, 15, look, light_text, GLASS_SOFTEST);
    glass_draw(screen, WIDE, HIGH, WIDE, &pill, &shape, look, &work);
}

/* What shows of a pane that slides out at the left or right is the same as in the middle. */
static void check_slide(void)
{
    static uint16_t whole[WIDE * HIGH];
    draw_on(0x3a7c, &clear_look, 1);
    memcpy(whole, screen, sizeof whole);
    for (int by = -308; by <= 308; by += 4) {
        struct glass_rect at = pill;
        at.left = (int16_t)(at.left + by);
        for (int i = 0; i < WIDE * HIGH; i++)
            screen[i] = 0x3a7c;
        glass_draw(screen, WIDE, HIGH, WIDE, &at, &shape, &clear_look, &work);
        for (int y = 0; y < HIGH; y++)
            for (int x = 0; x < WIDE; x++)
                if (x - by >= 0 && x - by < WIDE)
                    assert(screen[y * WIDE + x] == whole[y * WIDE + x - by]);
    }
}

/* All that a pane is drawn from was made for it, with every radius and clearness. */
static void check_fresh(void)
{
    static uint16_t first[WIDE * HIGH];
    for (int i = 0; i < 25 * 66 * 2; i++) {
        struct glass_look look = i & 1 ? clear_look : frosted;
        struct glass_rect at = {(int16_t)(20 + i % 4), 100, 200, 48};
        look.clear = (uint8_t)(i / 50 % 33);
        look.bend = (uint8_t)(i % 7);
        for (int fill = 0; fill < 2; fill++) {
            for (int p = 0; p < WIDE * HIGH; p++)
                screen[p] = (uint16_t)(p * 7919);
            memset(&work, fill ? 0xff : 0, sizeof work);
            memset(&shape, fill ? 0xff : 0, sizeof shape);
            glass_make_shape(&shape, i / 2 % 25, &look, 1, i % 4);
            glass_draw(screen, WIDE, HIGH, WIDE, &at, &shape, &look, &work);
            if (!fill)
                memcpy(first, screen, sizeof first);
        }
        assert(!memcmp(first, screen, sizeof first));
        assert(screen[124 * WIDE + 120] != (uint16_t)((124 * WIDE + 120) * 7919) ||
               look.clear == GLASS_CLEAR_FULL);
    }
}

/* The middle of a pane does not depend on its corners. */
static void check_radius(void)
{
    uint16_t middle = 0;
    for (int radius = 0; radius <= 15; radius++) {
        for (int i = 0; i < WIDE * HIGH; i++)
            screen[i] = 0x3a7c;
        glass_make_shape(&shape, radius, &clear_look, 1, radius % 4);
        glass_draw(screen, WIDE, HIGH, WIDE, &pill, &shape, &clear_look, &work);
        uint16_t here = screen[211 * WIDE + 160];
        assert(!radius || here == middle);
        middle = here;
    }
}

static void check_greys(void)
{
    for (int v = 0; v < 32; v++)
        for (int text = 0; text < 2; text++) {
            draw_on((uint16_t)(v << 11 | (v << 1 | v >> 4) << 5 | v), &clear_look,
                    text);
            for (int i = 0; i < WIDE * HIGH; i++) {
                int red = screen[i] >> 11, green = screen[i] >> 5 & 63;
                assert(abs(red - (screen[i] & 31)) <= 2 && abs(2 * red - green) <= 5);
            }
        }
}

static const uint16_t colors[] = {0,      0xffff, 0x07e0, 0x001f,
                                  0xffe0, 0x07ff, 0xf800, 0xf81f};

/* The contrast of black or light text to the middle of the pane on the screen. */
static double contrast(int light_text)
{
    double sum = 0;
    int count = 0;
    for (int y = pill.top + 9; y < pill.top + pill.height - 9; y++)
        for (int x = pill.left + 12; x < pill.left + pill.width - 12; x++) {
            sum += luminance(screen[y * WIDE + x]);
            count++;
        }
    return light_text ? 1.05 / (sum / count + .05) : (sum / count + .05) / .05;
}

/* The default look shows more of what is behind: 3 : 1 on the worst colours. */
static void check_defaults(void)
{
    static const uint8_t elements[] = {RVT_GLASS_NOW_PLAYING, RVT_GLASS_COVER_FLOW,
                                       RVT_GLASS_QUICK_SCROLL, RVT_GLASS_SEARCH};
    for (int dark = 0; dark < 2; dark++)
        for (unsigned e = 0; e < sizeof elements; e++)
            for (unsigned c = 0; c < sizeof colors / sizeof *colors; c++) {
                struct glass_look look;
                memcpy(&look,
                       glass_defaults[dark] + RVT_GLASS_PANES +
                           elements[e] * RVT_GLASS_PANE_BYTES,
                       sizeof look);
                draw_on(colors[c], &look, dark);
                assert(contrast(dark) >= 3);
            }
}

/* 4.5 : 1, but for light text on pure red and magenta, which it is 3 : 1 on. */
static void check_text(void)
{
    for (unsigned c = 0; c < sizeof colors / sizeof *colors; c++)
        for (int text = 0; text < 2; text++) {
            const struct glass_look *look = text ? &clear_look : &frosted;
            draw_on(colors[c], look, text);
            assert(contrast(text) >= (text && c > 5 ? 3 : 4.5));
        }
}

/* Softening keeps the mean of what is behind, and no sharp line stays. */
static void check_soft(void)
{
    struct glass_look plain = {.clear = GLASS_CLEAR_FULL, .vivid = 128};
    const struct glass_rect at = {20, 100, 200, 60};
    for (int soft = 0; soft <= GLASS_SOFTEST; soft++) {
        for (int i = 0; i < WIDE * HIGH; i++)
            screen[i] = i % WIDE % 16 == 5 ? 0xffff : 0;
        glass_make_shape(&shape, 12, &plain, 0, soft);
        glass_draw(screen, WIDE, HIGH, WIDE, &at, &shape, &plain, &work);
        int most = 0, sum = 0;
        for (int x = 101; x < 117; x++) {
            int blue = screen[130 * WIDE + x] & 31;
            most = blue > most ? blue : most;
            sum += blue;
        }
        static const int greatest[] = {31, 9, 9, 5};
        assert(most <= greatest[soft] && sum >= 24 && sum <= 40);
    }
}

/* A part of a layer comes back as it was, but for the pixels that changed. */
static void check_layer(void)
{
    enum { W = 40, H = 9, WIDTH = 33, ACROSS = 34 };

    static uint32_t layer[W * H], was[W * H];
    static uint16_t picture[ACROSS * H] __attribute__((aligned(4)));
    for (int i = 0; i < W * H; i++)
        was[i] = layer[i] = (uint32_t)rand() * 2654435761u;
    glass_take(picture, ACROSS, WIDTH, H, (uint8_t *)layer, W * 4);
    glass_put(picture, ACROSS, WIDTH, H, (uint8_t *)layer, W * 4);
    assert(!memcmp(layer, was, sizeof layer));
    picture[ACROSS + 2] = (uint16_t)~picture[ACROSS + 2];
    glass_put(picture, ACROSS, WIDTH, H, (uint8_t *)layer, W * 4);
    for (int i = 0; i < W * H; i++)
        assert(i == W + 2
                   ? layer[i] >> 24 == 255 && to_rgb565(layer[i]) == picture[ACROSS + 2]
                   : layer[i] == was[i]);
    static uint32_t copy[WIDTH * H];
    glass_copy((uint8_t *)copy, WIDTH * 4, (uint8_t *)layer, W * 4, WIDTH, H);
    assert(glass_same((uint8_t *)layer, W * 4, copy, WIDTH, H));
    for (int i = 0; i < W * H; i++) {
        layer[i] ^= 1u << i % 32;
        assert(glass_same((uint8_t *)layer, W * 4, copy, WIDTH, H) == (i % W >= WIDTH));
        layer[i] ^= 1u << i % 32;
    }
    layer[0] = 0;
    picture[0] = 0xffff;
    glass_put(picture, ACROSS, 1, 1, (uint8_t *)layer, W * 4);
    assert(layer[0] == 0xffffffffu);
}

static void check_bar(void)
{
    enum { W = 64, H = 32, EMPTY = 0x5a5a5a5a };

    static uint32_t layer[W * H];
    struct glass_bar look = {{1, 2, 3, 90}, {4, 5, 6, 255}, {7, 8, 9, 255}, 0};
    for (int i = 0; i < 20000; i++) {
        look.radius = (uint8_t)(i % 13 == 12 ? GLASS_ROUND : i % 13);
        struct glass_rect at = {(int16_t)(rand() % 80 - 20), (int16_t)(rand() % 40 - 8),
                                (int16_t)(20 + rand() % 60),
                                (int16_t)(1 + rand() % 23)};
        struct glass_rect clip = {(int16_t)(rand() % 20), (int16_t)(rand() % 10),
                                  (int16_t)(rand() % 44), (int16_t)(rand() % 22)};
        for (int k = 0; k < W * H; k++)
            layer[k] = EMPTY;
        glass_draw_bar((uint8_t *)layer, W * 4, &at, rand() % 300 - 20, &look, &clip);
        for (int k = 0; k < W * H; k++) {
            int x = k % W - clip.left, y = k / W - clip.top;
            assert(layer[k] == EMPTY ||
                   (x >= 0 && y >= 0 && x < clip.width && y < clip.height));
        }
    }
}

static void check_selection(void)
{
    for (int i = 0; i < 4000; i++) {
        const struct glass_selection bar = {.width = 60 + rand() % 260,
                                            .height = 23 + rand() % 31,
                                            .radius = 1 + rand() % 11,
                                            .under = {10, 200, 30},
                                            .look = clear_look};
        int x = rand() % bar.width, y = rand() % bar.height;
        uint32_t color = glass_selection_color(&bar, x, y);
        assert(color >> 24 == 255);
        assert(color == glass_selection_color(&bar, bar.width - 1 - x, y));
    }
}

int main(void)
{
    srand(1);
    check_place();
    check_slide();
    check_fresh();
    check_radius();
    check_greys();
    check_text();
    check_defaults();
    check_soft();
    check_layer();
    check_bar();
    check_selection();
    puts("Glass passed");
    return 0;
}
