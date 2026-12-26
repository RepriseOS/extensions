/* SPDX-License-Identifier: GPL-3.0-only */

/* The round ends of Now Playing's bar over a bitmap in host memory: which pixels
 * change, that a second pass changes nothing, that the bar's height limits the
 * radius, which bars are left alone, and that the knob and marks keep the shape. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "osos-2.0.5.h"

/* Room for the host's pointers. */
#undef Bitmap_stride
#undef Bitmap_format
#undef Bitmap_bounds
#undef GraphicsContext_origin_x
#undef GraphicsContext_clip_top
#undef GraphicsContext_clip_left
#undef GraphicsContext_clip_right
#define Bitmap_stride 0x10
#define Bitmap_format 0x18
#define Bitmap_bounds 0x20
#define GraphicsContext_origin_x 0x38
#define GraphicsContext_clip_top 0x40
#define GraphicsContext_clip_left 0x44
#define GraphicsContext_clip_right 0x4c

#include "../playback_bar.c"

enum {
    WIDTH = 100,
    HEIGHT = 40,
    LEFT = 4,
    TOP = 6,
    VIEW_W = 80,
    VIEW_H = 28,
    BAR = 14
};

static uint32_t pixels[HEIGHT][WIDTH], before[HEIGHT][WIDTH];
static uint8_t bitmap[64], context[128], view[1024], cache[256];
static int theme_radius, bound, binds_allowed = 2, continued;
static uint32_t expected[6]; /* what Apple's code gets */
static unsigned corner_at_next;
static int mark = -1; /* the column of a mark Apple draws in the last step */

rv_extension_handle self;

int style_playback_radius(void)
{
    return theme_radius;
}

int(rv_hook_bind)(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s, (void)hook;
    if (bound == binds_allowed)
        return RV_BAD_SITE;
    bound++;
    return RV_OK;
}

int(rv_hook_unbind)(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s, (void)hook;
    bound--;
    return RV_OK;
}

static unsigned alpha_at(int x, int y)
{
    return pixels[TOP + y][LEFT + x] >> 24;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    const uint32_t got[] = {a, b, c, d, e, f};
    assert(next == &continued && !memcmp(got, expected, sizeof got));
    continued++;
    corner_at_next = alpha_at(0, 0);
    for (int y = 0; mark >= 0 && y < BAR; y++)
        pixels[TOP + y][LEFT + mark] = 0xff654321;
    return 7;
}

static unsigned row_alpha(int y, int bar)
{
    return y < bar ? 255 : y == bar || y > 2 * bar ? 0 : 80 - 5 * (unsigned)(y - bar);
}

/* A bar of `bar` rows, a gap of one row and a fading reflection. */
static void draw_bar(int bar)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++)
            pixels[y][x] = 0xff123456;
    for (int y = 0; y < VIEW_H; y++)
        for (int x = 0; x < VIEW_W; x++)
            pixels[TOP + y][LEFT + x] = row_alpha(y, bar) << 24 | 0x654321;
    memcpy(before, pixels, sizeof pixels);
}

static void set_up(void)
{
    static const int32_t bounds[] = {0, 0, HEIGHT, WIDTH};
    static const int32_t clip[] = {TOP, LEFT, TOP + VIEW_H, LEFT + VIEW_W};
    RV_FIELD(bitmap, Bitmap_pixels, void *) = pixels;
    RV_FIELD(bitmap, Bitmap_stride, uint32_t) = WIDTH * 4;
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888;
    memcpy(bitmap + Bitmap_bounds, bounds, sizeof bounds);
    RV_FIELD(context, GraphicsContext_bitmap, void *) = bitmap;
    RV_FIELD(context, GraphicsContext_origin_x, int32_t) = LEFT;
    memcpy(context + GraphicsContext_clip_top, clip, sizeof clip);
}

static void choose(int value)
{
    playback_bar_set(value);
    playback_bar_follow();
}

/* Every pixel against the shape: colours stay, and only corners lose alpha. */
static void check_shape(int bar, int r)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            int row = y - TOP, column = x - LEFT;
            unsigned was = before[y][x], want = was >> 24;
            if (row >= 0 && row < VIEW_H && column >= 0 && column < VIEW_W && want) {
                int from_end = row >= bar            ? row - bar - 1
                               : row < bar - 1 - row ? row
                                                     : bar - 1 - row;
                int side = column < VIEW_W - 1 - column ? column : VIEW_W - 1 - column;
                if (from_end < r && side < r)
                    want = want * corner_coverage(side, from_end, r) / 255;
            }
            assert(pixels[y][x] == ((was & 0xffffff) | want << 24));
        }
}

static void test_shape(void)
{
    static const struct {
        int choice, theme, bar, radius;
    } cases[] = {
        {BAR_ROUNDED, 0, BAR, 5}, {BAR_PILL, 0, BAR, 7},  {BAR_PILL, 0, 7, 3},
        {BAR_THEME, 3, BAR, 3},   {BAR_THEME, 14, 10, 5},
    };

    for (unsigned i = 0; i < RV_COUNT(cases); i++) {
        theme_radius = cases[i].theme;
        choose(cases[i].choice);
        assert(bound == 2);
        draw_bar(cases[i].bar);
        round_ends(context, LEFT_END | RIGHT_END);
        check_shape(cases[i].bar, cases[i].radius);
        assert(alpha_at(0, 0) < 255 && alpha_at(VIEW_W / 2, 0) == 255);
        round_ends(context, LEFT_END | RIGHT_END);
        check_shape(cases[i].bar, cases[i].radius);
        /* A redraw of the left half puts its square end back. */
        for (int y = 0; y < HEIGHT; y++)
            memcpy(pixels[y], before[y], sizeof pixels[y] / 2);
        round_ends(context, LEFT_END | RIGHT_END);
        check_shape(cases[i].bar, cases[i].radius);
    }
}

static void check_untouched(void)
{
    round_ends(context, LEFT_END | RIGHT_END);
    assert(!memcmp(pixels, before, sizeof pixels));
}

static void test_left_alone(void)
{
    choose(BAR_ROUNDED);
    draw_bar(BAR);
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888 + 1;
    check_untouched();
    set_up();
    RV_FIELD(context, GraphicsContext_clip_top + 4, int32_t) = -1;
    check_untouched();
    set_up();
    RV_FIELD(context, GraphicsContext_clip_top + 12, int32_t) = WIDTH + 1;
    check_untouched();
    set_up();
    RV_FIELD(bitmap, Bitmap_pixels, void *) = NULL;
    check_untouched();
    set_up();
    RV_FIELD(context, GraphicsContext_clip_top + 8, int32_t) = TOP + ROWS + 1;
    check_untouched();
    set_up();
    RV_FIELD(context, GraphicsContext_clip_right, int32_t) = LEFT + 2 * ROWS - 1;
    check_untouched();
    set_up();
    memset(pixels, 0, sizeof pixels); /* nothing drawn yet */
    memcpy(before, pixels, sizeof pixels);
    check_untouched();
}

static void slots(uint32_t left, uint32_t middle, uint32_t right)
{
    RV_FIELD(view, ProgressBar_empty_left_resource, uint32_t) = left;
    RV_FIELD(view, ProgressBar_empty_middle_resource, uint32_t) = middle;
    RV_FIELD(view, ProgressBar_empty_right_resource, uint32_t) = right;
}

static uint32_t knob(const int32_t *target)
{
    const uint32_t args[] = {
        (uint32_t)cache, (uint32_t)context, 3, (uint32_t)target, 200, 0};
    memcpy(expected, args, sizeof args);
    return draw_knob(cache, context, 3, target, &continued, 200);
}

static uint32_t marks_step(void)
{
    const uint32_t args[] = {(uint32_t)view, (uint32_t)context, 5, 0, 0, 0};
    memcpy(expected, args, sizeof args);
    return draw_marks(view, context, 5, &continued);
}

static void test_draw(void)
{
    choose(BAR_ROUNDED);
    slots(1, 1, 1);
    draw_bar(BAR);
    assert(marks_step() == 7 && continued == 1);
    check_shape(BAR, 5);

    /* Caps of their own stay. */
    slots(1, 2, 3);
    draw_bar(BAR);
    marks_step();
    assert(!memcmp(pixels, before, sizeof pixels));

    /* A mark in the curve is cut with the bar. */
    slots(1, 1, 1);
    mark = 1;
    draw_bar(BAR);
    marks_step();
    check_shape(BAR, 5);
    mark = -1;

    /* The ends are round before the knob; the knob's pixels stay. */
    static const int32_t at_left[] = {0, -6, 14, 7};
    static const int32_t inside[] = {0, 5, 14, 18};
    static const int32_t at_right[] = {0, VIEW_W - 7, 14, VIEW_W + 6};
    RV_FIELD(cache, BitmapCache_resource_id, uint32_t) =
        RES_NowPlaying_ProgressBar_Scrub_Image;
    for (int marks = 0; marks < 2; marks++) {
        RV_FIELD(view, ProgressBar_marker_count, uint32_t) = (uint32_t)marks;
        draw_bar(BAR);
        assert(knob(at_left) == 7);
        assert(corner_at_next < 255);
        pixels[TOP][LEFT] = 0xffabcdef;
        mark = marks ? VIEW_W - 1 : -1;
        marks_step();
        assert(pixels[TOP][LEFT] == 0xffabcdef && alpha_at(VIEW_W - 1, 0) < 255);

        mark = -1;
        draw_bar(BAR);
        knob(at_right);
        pixels[TOP][LEFT + VIEW_W - 1] = 0xffabcdef;
        mark = marks ? 0 : -1;
        marks_step();
        assert(alpha_at(VIEW_W - 1, 0) == 255 && alpha_at(0, 0) < 255);

        mark = -1;
        draw_bar(BAR);
        knob(inside);
        mark = marks ? 0 : -1;
        marks_step();
        check_shape(BAR, 5);
        mark = -1;
    }
    /* Pill rounds half the height, less than its largest radius: a knob beyond the
     * curve leaves that end to be rounded again. The reflection stays as it was
     * with the knob in the middle of the bar. */
    static const int32_t past_curve[] = {0, 10, 14, 23};
    static const int32_t middle[] = {0, VIEW_W / 2 - 6, 14, VIEW_W / 2 + 7};
    choose(BAR_PILL);
    draw_bar(BAR);
    knob(past_curve);
    mark = 1;
    marks_step();
    check_shape(BAR, 7);
    draw_bar(BAR);
    knob(middle);
    pixels[TOP + BAR][LEFT + VIEW_W / 2] = before[TOP + BAR][LEFT + VIEW_W / 2] =
        0x4f123456;
    marks_step();
    mark = -1;
    check_shape(BAR, 7);
    choose(BAR_ROUNDED);

    /* The next bar is a draw of its own. */
    draw_bar(BAR);
    marks_step();
    check_shape(BAR, 5);

    /* Another bar's knob. */
    RV_FIELD(cache, BitmapCache_resource_id, uint32_t) = 1;
    draw_bar(BAR);
    knob(inside);
    assert(!memcmp(pixels, before, sizeof pixels));
}

static void test_hooks(void)
{
    theme_radius = 0;
    choose(BAR_THEME);
    assert(!bound);
    choose(BAR_SQUARE);
    assert(!bound);
    binds_allowed = 1;
    choose(BAR_PILL);
    assert(!bound);
    binds_allowed = 2;
    choose(BAR_PILL);
    choose(BAR_ROUNDED);
    assert(bound == 2);
    choose(BAR_SQUARE);
    assert(!bound);
}

int main(void)
{
    set_up();
    test_shape();
    test_left_alone();
    test_draw();
    test_hooks();
    puts("Playback bar contracts passed");
    return 0;
}
