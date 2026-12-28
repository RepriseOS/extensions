/* SPDX-License-Identifier: GPL-3.0-only */

/* The round ends of Now Playing's bar over a bitmap in host memory: which pixels
 * change over nothing and over a strip, that a second draw changes nothing, that the
 * bar's height limits the radius, which bars are left alone, and that the knob and
 * marks keep the shape. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osos-2.0.5.h"
#include "rvt.h"

/* Room for the host's pointers. */
#undef Bitmap_stride
#undef Bitmap_format
#undef Bitmap_bounds
#undef GraphicsContext_origin_x
#undef GraphicsContext_origin_y
#undef GraphicsContext_clip_top
#undef GraphicsContext_bytes
#undef ProgressBar_empty_left_cache
#define Bitmap_stride 0x10
#define Bitmap_format 0x18
#define Bitmap_bounds 0x20
#define GraphicsContext_origin_x 0x38
#define GraphicsContext_origin_y 0x3c
#define GraphicsContext_clip_top 0x40
#define GraphicsContext_bytes 0x80
#define ProgressBar_empty_left_cache 0x200

/* The bitmap bank is the bar's bitmap. */
static uint8_t host_bank[RVT_BMAP_HEADER_BYTES + 4 + 256 * 4 + 256];

#include "../bmap.c"
#include "../playback_bar.c"
#define art host_bank

enum {
    WIDTH = 100,
    HEIGHT = 40,
    LEFT = 4,
    TOP = 6,
    VIEW_W = 80,
    VIEW_H = 28,
    BAR = 14
};

static uint32_t pixels[HEIGHT][WIDTH], before[HEIGHT][WIDTH], below[HEIGHT][WIDTH];
static uint8_t bitmap[64], context[128], view[1024], knob_cache[256], tile_cache[256];
static struct layout art_layout;
static int theme_radius, bound, binds_allowed = 3, continued, blocks;
static int bar_rows, solid = 255;                    /* of the art */
static int from_column, to_column, from_row, to_row; /* what a redraw covers */
static uint32_t expected[6];                         /* what Apple's code gets */
static const int32_t *knob_target;
static uint32_t knob_color;
static int mark = -1; /* the column of a mark Apple draws in the last step */
static int corner_before_knob;

rv_extension_handle self;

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

void *(rv_alloc)(rv_extension_handle s, uint32_t bytes)
{
    (void)s;
    blocks++;
    return calloc(1, bytes);
}

void(rv_free)(rv_extension_handle s, void *block)
{
    (void)s;
    blocks -= block != NULL;
    free(block);
}

void *GraphicsContext_ConstructDefault(void *out)
{
    memset(out, 0xa5, GraphicsContext_bytes);
    return out;
}

void View_BindGraphicsContextToBounds(void *v, void *out)
{
    assert(v == view);
    memcpy(out, context, GraphicsContext_bytes);
}

static int32_t bar_view[] = {0, 0, VIEW_H, VIEW_W};

void View_GetLocalBounds(void *v, int32_t *rect)
{
    assert(v == view);
    memcpy(rect, bar_view, sizeof bar_view);
}

static unsigned alpha_at(int x, int y)
{
    return pixels[TOP + y][LEFT + x] >> 24;
}

static unsigned row_alpha(int y, int bar)
{
    unsigned full = (unsigned)solid;
    return y < bar                   ? full
           : y == bar || y > 2 * bar ? 0
                                     : (80 - 5 * (unsigned)(y - bar)) * full / 255;
}

/* Source over, in straight alpha. */
static uint32_t over(uint32_t top, uint32_t under_it)
{
    unsigned a = top >> 24, b = (under_it >> 24) * (255 - a) / 255, all = a + b;
    uint32_t out = all << 24;
    for (int shift = 0; all && shift < 24; shift += 8)
        out |= ((top >> shift & 255) * a + (under_it >> shift & 255) * b) / all
               << shift;
    return out;
}

/* The header of a bitmap one pixel wide, which sets art_layout too. */
static void set_header(uint32_t format, uint32_t depth, uint32_t colors,
                       uint32_t height)
{
    uint32_t palette = colors ? 4 + colors * 4 : 0;
    uint32_t bytes = palette + height * depth / 8;
    memset(art, 0, RVT_BMAP_HEADER_BYTES);
    RV_FIELD(art, BMap_format, uint16_t) = (uint16_t)format;
    RV_FIELD(art, BMap_stride, uint16_t) = (uint16_t)(depth / 8);
    RV_FIELD(art, BMap_depth, uint16_t) = (uint16_t)depth;
    RV_FIELD(art, BMap_bounds + 8, uint32_t) = height;
    RV_FIELD(art, BMap_bounds + 12, uint32_t) = 1;
    RV_FIELD(art, BMap_payload_bytes, uint32_t) = bytes;
    if (colors)
        RV_FIELD(art, BMap_colors, uint32_t) = colors;
    assert(bmap_layout(art, BMap_payload + bytes, &art_layout));
}

/* A bar of `bar` rows, a gap of one row and a fading reflection. */
static void set_art(int bar)
{
    bar_rows = bar;
    set_header(BMapFormat_Indexed8, 8, 256, VIEW_H);
    for (int y = 0; y < VIEW_H; y++) {
        art[art_layout.pixels + (uint32_t)y] = (uint8_t)(200 - y);
        art[art_layout.start + (200 - (uint32_t)y) * 4 + 3] =
            (uint8_t)row_alpha(y, bar);
    }
}

/* What is under the bar: nothing, or a strip that lets some of the video through. */
static void set_below(uint32_t color)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++)
            below[y][x] = color;
    memcpy(pixels, below, sizeof pixels);
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            int row = y - TOP, column = x - LEFT;
            before[y][x] = color;
            if (row >= 0 && row < VIEW_H && column >= 0 && column < VIEW_W)
                before[y][x] = over(row_alpha(row, bar_rows) << 24 | 0x654321, color);
        }
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    const uint32_t got[] = {a, b, c, d, e, f};
    continued++;
    if (next == &knob_target) {
        assert(!memcmp(got, expected, sizeof got));
        corner_before_knob = (int)alpha_at(0, 0);
        for (int y = 0; y < bar_rows; y++)
            for (int x = knob_target[1]; x < knob_target[3]; x++)
                if (x >= 0 && x < VIEW_W)
                    pixels[TOP + y][LEFT + x] = knob_color;
        return 7;
    }
    if (next == &mark) {
        const uint32_t args[] = {(uint32_t)view, (uint32_t)context, 5, 0, 0, 0};
        assert(!memcmp(got, args, sizeof got));
        for (int y = 0; mark >= 0 && y < bar_rows; y++)
            pixels[TOP + y][LEFT + mark] = 0xff654321;
        return 7;
    }
    /* Apple's draw. */
    const uint32_t args[] = {(uint32_t)view, 3, 4, 0, 0, 0};
    assert(next == &bound && !memcmp(got, args, sizeof got));
    for (int y = from_row; y < to_row; y++)
        for (int x = from_column; x < to_column; x++)
            pixels[TOP + y][LEFT + x] = before[TOP + y][LEFT + x];
    if (knob_target) {
        const uint32_t knob_args[] = {
            (uint32_t)knob_cache, (uint32_t)context, 3, (uint32_t)knob_target, 200, 0};
        memcpy(expected, knob_args, sizeof expected);
        assert(draw_knob(knob_cache, context, 3, knob_target, &knob_target, 200) == 7);
    }
    assert(draw_marks(view, context, 5, &mark) == 7);
    return 8;
}

/* A redraw of these columns: what is under the bar, then the bar. */
static void redraw_rows(int from, int to, int top, int bottom)
{
    int32_t *clip = &RV_FIELD(context, GraphicsContext_clip_top, int32_t);
    const int32_t part[] = {TOP + top, LEFT + from, TOP + bottom, LEFT + to};
    memcpy(clip, part, sizeof part);
    from_column = from;
    to_column = to;
    from_row = top;
    to_row = bottom;
    for (int y = top; y < bottom; y++)
        memcpy(&pixels[TOP + y][LEFT + from], &below[TOP + y][LEFT + from],
               (size_t)(to - from) * 4);
    assert(draw_bar(view, (void *)3, (const int32_t *)4, &bound) == 8);
    assert(!drawn.rows);
}

static void redraw(int from, int to)
{
    redraw_rows(from, to, 0, VIEW_H);
}

static void redraw_all(void)
{
    redraw(0, VIEW_W);
}

static void slots(uint32_t left, uint32_t middle, uint32_t right)
{
    RV_FIELD(view, ProgressBar_empty_left_resource, uint32_t) = left;
    RV_FIELD(view, ProgressBar_empty_middle_resource, uint32_t) = middle;
    RV_FIELD(view, ProgressBar_empty_right_resource, uint32_t) = right;
}

static void set_up(void)
{
    static const int32_t bounds[] = {0, 0, HEIGHT, WIDTH};
    RV_FIELD(bitmap, Bitmap_pixels, void *) = pixels;
    RV_FIELD(bitmap, Bitmap_stride, uint32_t) = WIDTH * 4;
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888;
    memcpy(bitmap + Bitmap_bounds, bounds, sizeof bounds);
    RV_FIELD(context, GraphicsContext_bitmap, void *) = bitmap;
    static const int32_t whole[] = {0, 0, VIEW_H, VIEW_W};
    memcpy(bar_view, whole, sizeof whole);
    RV_FIELD(context, GraphicsContext_origin_x, int32_t) = LEFT;
    RV_FIELD(context, GraphicsContext_origin_y, int32_t) = TOP;
    slots(1, 1, 1);
    RV_FIELD(view, ProgressBar_empty_left_cache, void *) = tile_cache;
    tile_cache[BitmapCache_loaded] = 1;
    RV_FIELD(tile_cache + BitmapCache_bitmap, Bitmap_pixels, void *) =
        art + RVT_BMAP_HEADER_BYTES;
}

static void choose(int value)
{
    playback_bar_shape(value == BAR_THEME     ? theme_radius
                       : value == BAR_ROUNDED ? 5
                       : value == BAR_PILL    ? RVT_PLAYBACK_RADIUS_MAX
                                              : 0);
}

static int near(unsigned a, unsigned b)
{
    return a > b ? a - b <= 2 : b - a <= 2;
}

/* Every pixel against the shape: the bar inside the curve, what was under it
 * outside, and a mix on it. */
static void check_shape(int r)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            int row = y - TOP, column = x - LEFT, bar = bar_rows;
            uint32_t want = before[y][x], got = pixels[y][x];
            unsigned inside = 255;
            if (row >= 0 && row < VIEW_H && column >= 0 && column < VIEW_W &&
                row != bar) {
                int from_end = row > bar             ? row - bar - 1
                               : row < bar - 1 - row ? row
                                                     : bar - 1 - row;
                int side = column < VIEW_W - 1 - column ? column : VIEW_W - 1 - column;
                if (from_end < r && side < r)
                    inside = corner_coverage(side, from_end, r);
            }
            if (inside == 255) {
                assert(got == want);
                continue;
            }
            if (!inside) {
                assert(got == below[y][x]);
                continue;
            }
            /* The mix as light that reaches the eye over black. */
            assert(near(got >> 24,
                        ((want >> 24) * inside + (below[y][x] >> 24) * (255 - inside)) /
                            255));
            for (int shift = 0; shift < 24; shift += 8) {
                unsigned light = (got >> shift & 255) * (got >> 24) / 255;
                unsigned a = (want >> shift & 255) * (want >> 24) / 255;
                unsigned b = (below[y][x] >> shift & 255) * (below[y][x] >> 24) / 255;
                assert(near(light, (a * inside + b * (255 - inside)) / 255));
            }
        }
}

static const uint32_t grounds[] = {0, 0xc0101010, 0xff203040};

static void test_shape(void)
{
    static const struct {
        int choice, theme, bar, solid, radius;
    } cases[] = {
        {BAR_ROUNDED, 0, BAR, 255, 5}, {BAR_PILL, 0, BAR, 255, 7},
        {BAR_PILL, 0, 7, 255, 3},      {BAR_THEME, 3, BAR, 255, 3},
        {BAR_THEME, 14, 10, 255, 5},   {BAR_PILL, 0, BAR, 90, 7},
    };

    for (unsigned i = 0; i < RV_COUNT(cases); i++)
        for (unsigned g = 0; g < RV_COUNT(grounds); g++) {
            theme_radius = cases[i].theme;
            choose(cases[i].choice);
            assert(bound == 3 && blocks == 1);
            solid = cases[i].solid;
            set_art(cases[i].bar);
            set_below(grounds[g]);
            redraw_all();
            check_shape(cases[i].radius);
            redraw_all();
            check_shape(cases[i].radius);
            /* A redraw of a part leaves the other end as it was. */
            redraw(0, VIEW_W / 2);
            check_shape(cases[i].radius);
            redraw(3, 20);
            check_shape(cases[i].radius);
            redraw(VIEW_W / 2, VIEW_W);
            check_shape(cases[i].radius);
            redraw_rows(0, VIEW_W, 2, VIEW_H);
            check_shape(cases[i].radius);
            redraw_rows(5, VIEW_W - 1, 1, 4);
            check_shape(cases[i].radius);
        }
    solid = 255;
}

static void test_argb_art(void)
{
    choose(BAR_PILL);
    set_art(6);
    set_header(BMapFormat_BGRA8888, 32, 0, VIEW_H);
    for (int y = 0; y < VIEW_H; y++)
        art[art_layout.pixels + (uint32_t)y * 4 + 3] = (uint8_t)row_alpha(y, 6);
    set_below(grounds[1]);
    redraw_all();
    check_shape(3);
}

static void check_untouched(void)
{
    redraw_all();
    assert(!memcmp(pixels, before, sizeof pixels));
    set_up();
    set_below(grounds[1]);
}

static void test_left_alone(void)
{
    choose(BAR_ROUNDED);
    set_art(BAR);
    set_below(grounds[1]);
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888 + 1;
    check_untouched();
    RV_FIELD(context, GraphicsContext_origin_x, int32_t) = -1;
    check_untouched();
    RV_FIELD(context, GraphicsContext_origin_y, int32_t) = HEIGHT - VIEW_H + 1;
    check_untouched();
    RV_FIELD(bitmap, Bitmap_pixels, void *) = NULL;
    check_untouched();
    RV_FIELD(context, GraphicsContext_bitmap, void *) = NULL;
    check_untouched();
    bar_view[2] = ROWS + 1;
    check_untouched();
    bar_view[3] = 2 * ROWS - 1;
    check_untouched();
    slots(1, 2, 3); /* caps of their own */
    check_untouched();
    tile_cache[BitmapCache_loaded] = 0;
    check_untouched();
    RV_FIELD(view, ProgressBar_empty_left_cache, void *) = NULL;
    check_untouched();
    RV_FIELD(tile_cache + BitmapCache_bitmap, Bitmap_pixels, void *) = art;
    check_untouched();
    set_header(BMapFormat_Indexed8, 8, 256, ROWS + 1);
    check_untouched();
    set_art(BAR);
    set_header(BMapFormat_Mask8, 8, 0, VIEW_H);
    check_untouched();
    memset(art, 0, sizeof art); /* clear art */
    set_header(BMapFormat_Indexed8, 8, 256, VIEW_H);
    check_untouched();
}

static void test_knob_and_marks(void)
{
    static const int32_t at_left[] = {0, -6, 14, 7}, inside[] = {0, 20, 14, 33};
    static const int32_t at_right[] = {0, VIEW_W - 7, 14, VIEW_W + 6};
    static const int32_t past_curve[] = {0, 10, 14, 23};
    choose(BAR_ROUNDED);
    set_art(BAR);
    knob_color = 0xffabcdef;
    RV_FIELD(knob_cache, BitmapCache_resource_id, uint32_t) =
        RES_NowPlaying_ProgressBar_Scrub_Image;
    for (unsigned g = 0; g < RV_COUNT(grounds); g++) {
        /* A mark in the curve is cut with the bar. */
        set_below(grounds[g]);
        mark = 1;
        redraw_all();
        assert(pixels[TOP][LEFT + 1] != 0xff654321);
        assert(pixels[TOP + BAR / 2][LEFT + 1] == 0xff654321);
        mark = -1;

        for (int marks = 0; marks < 2; marks++) {
            RV_FIELD(view, ProgressBar_marker_count, uint32_t) = (uint32_t)marks;
            /* The ends are round before the knob; the knob stays whole. */
            knob_target = at_left;
            mark = marks ? VIEW_W - 1 : -1;
            redraw_all();
            assert(corner_before_knob == (int)(grounds[g] >> 24));
            for (int y = 0; y < BAR; y++)
                for (int x = 0; x < 7; x++)
                    assert(pixels[TOP + y][LEFT + x] == knob_color);
            assert(pixels[TOP][LEFT + VIEW_W - 1] == grounds[g]);

            knob_target = at_right;
            mark = marks ? 0 : -1;
            redraw_all();
            for (int y = 0; y < BAR; y++)
                for (int x = VIEW_W - 7; x < VIEW_W; x++)
                    assert(pixels[TOP + y][LEFT + x] == knob_color);
            assert(pixels[TOP][LEFT] == grounds[g]);

            knob_target = inside;
            mark = marks ? 0 : -1;
            redraw_all();
            assert(pixels[TOP][LEFT] == grounds[g]);
            assert(pixels[TOP][LEFT + VIEW_W - 1] == grounds[g]);
            assert(pixels[TOP][LEFT + 20] == knob_color);
            mark = -1;
        }
        /* Pill rounds half the height, less than its largest radius: a knob beyond
         * the curve leaves that end to be cut again. */
        choose(BAR_PILL);
        knob_target = past_curve;
        mark = 0;
        redraw_all();
        assert(pixels[TOP][LEFT] == grounds[g]);
        mark = -1;
        choose(BAR_ROUNDED);

        /* The next bar is a draw of its own, with another bar's knob. */
        knob_target = NULL;
        redraw_all();
        check_shape(5);
        RV_FIELD(knob_cache, BitmapCache_resource_id, uint32_t) = 1;
        knob_color = 0;
        knob_target = (const int32_t[]){0, 40, 14, 40};
        redraw_all();
        check_shape(5);
        knob_target = NULL;
        knob_color = 0xffabcdef;
        RV_FIELD(knob_cache, BitmapCache_resource_id, uint32_t) =
            RES_NowPlaying_ProgressBar_Scrub_Image;
    }
}

static void test_hooks(void)
{
    theme_radius = 0;
    choose(BAR_THEME);
    assert(!bound);
    choose(BAR_SQUARE);
    assert(!bound);
    for (binds_allowed = 0; binds_allowed < 3; binds_allowed++) {
        choose(BAR_PILL);
        assert(!bound && !blocks);
    }
    choose(BAR_PILL);
    choose(BAR_ROUNDED);
    assert(bound == 3 && blocks == 1);
    choose(BAR_SQUARE);
    assert(!bound && !blocks);
}

int main(void)
{
    set_up();
    test_shape();
    test_argb_art();
    test_left_alone();
    test_knob_and_marks();
    assert(continued);
    test_hooks();
    puts("Playback bar contracts passed");
    return 0;
}
