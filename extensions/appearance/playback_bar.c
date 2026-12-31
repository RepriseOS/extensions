/* SPDX-License-Identifier: GPL-3.0-only */

/* Round ends for the bar of Now Playing and of the video player. Apple draws it
 * from one bitmap, repeated from end to end, so artwork cannot round it. Bars with
 * end caps of their own, such as the Brightness slider, keep them.
 *
 * The bar shares a bitmap with what lies under it: nothing in Now Playing, a dark
 * strip in the video player. The pixels at both ends are kept before Apple draws the
 * bar, and what is outside the curve is mixed back from them. This comes after the
 * chapter marks and before the scrubbing knob, which stays whole. Apple draws marks
 * last: with a knob, the ends it does not touch are cut a second time.
 *
 * A redraw may cover a part of the bar only. The pixels it leaves alone are the same
 * before and after, and mixing them changes nothing. */

#include "bmap.h"
#include "catalog_bank.inc"
#include "corner.h"
#include "ext.h"
#include "list_rows.h"
#include "osos-2.0.5.h"
#include "pixel.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"

enum {
    COLUMNS = RVT_PLAYBACK_RADIUS_MAX,
    ROWS = 32,
    LEFT_END = 1,
    RIGHT_END = 2,
};

static int radius; /* on the screen; 0 is Apple's bar */
static int hooked;
static const void *drawn_view;    /* the bar of this draw */
static int knob_drawn, knob_ends; /* in this draw; the ends it touches */

/* How much of each pixel of a corner is inside a curve of `curve_radius`. */
static uint8_t curve[RVT_PLAYBACK_RADIUS_MAX][RVT_PLAYBACK_RADIUS_MAX];
static int curve_radius;

static void set_curve(int r)
{
    if (r == curve_radius)
        return;
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++)
            curve[y][x] = (uint8_t)corner_coverage(x, y, r);
    curve_radius = r;
}

/* The part of a bitmap that shows the bar. */
struct area {
    uint8_t *pixels;
    uint32_t stride;
    int rows, width;
    int left; /* in the bar's view */
};

/* The whole bar. The context's clip may be less: the part a redraw covers. */
static int find_area(void *view, const void *context, struct area *a)
{
    int32_t bar[4];
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    if (!bitmap)
        return 0;
    const int32_t *size = (const int32_t *)(bitmap + Bitmap_bounds);
    View_GetLocalBounds(view, bar);
    int top = bar[0] + RV_FIELD(context, GraphicsContext_origin_y, int32_t);
    int left = bar[1] + RV_FIELD(context, GraphicsContext_origin_x, int32_t);
    a->rows = bar[2] - bar[0];
    a->width = bar[3] - bar[1];
    a->left = bar[1];
    a->stride = RV_FIELD(bitmap, Bitmap_stride, uint32_t);
    a->pixels = RV_FIELD(bitmap, Bitmap_pixels, uint8_t *);
    if (!a->pixels ||
        RV_FIELD(bitmap, Bitmap_format, uint16_t) != BMapFormat_BGRA8888 ||
        a->rows <= 0 || a->rows > ROWS || a->width < 2 * ROWS || top < size[0] ||
        left < size[1] || top + a->rows > size[2] || left + a->width > size[3])
        return 0;
    a->pixels += (uint32_t)(top - size[0]) * a->stride + (uint32_t)(left - size[1]) * 4;
    return 1;
}

/* Both ends as they were before this draw, from the outer column inwards. */
struct ends {
    uint32_t at[ROWS][2][COLUMNS];
};
static struct ends *under;
static struct area drawn; /* no rows outside a draw to round */

static uint32_t *end_pixel(const struct area *a, int y, int right, int x)
{
    return (uint32_t *)(a->pixels + (uint32_t)y * a->stride) +
           (right ? a->width - 1 - x : x);
}

static void keep_ends(void *view)
{
    uint32_t context[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(context);
    View_BindGraphicsContextToBounds(view, context);
    if (!find_area(view, context, &drawn)) {
        drawn.rows = 0;
        return;
    }
    for (int y = 0; y < drawn.rows; y++)
        for (int right = 0; right < 2; right++)
            for (int x = 0; x < COLUMNS; x++)
                under->at[y][right][x] = *end_pixel(&drawn, y, right, x);
}

/* The rows of the bar's art: the bar from `top` to `bottom`, then its reflection,
 * which is less than half as opaque. */
struct profile {
    int top, bottom, reflection, rows;
};
static struct profile profile;

/* The bitmap of Apple's bank that holds `pixels`, NULL for another one. Its data length
 * is the word before the data, which starts at BMap_payload or a word later. */
static const uint8_t *bank_bitmap(const uint8_t *pixels, struct layout *art)
{
    uintptr_t at = (uintptr_t)pixels - CATALOG_BASE;
    if (at < RVT_BMAP_HEADER_BYTES || at >= CATALOG_BANK_BYTES)
        return NULL;
    const uint8_t *data = pixels - RVT_BMAP_HEADER_BYTES;
    for (uint32_t start = BMap_payload; start <= BMap_payload + 4; start += 4) {
        uint32_t bytes = le32(data + start - 4), left = CATALOG_BANK_BYTES - at;
        if (bytes < left && bmap_layout(data, start + bytes, art))
            return data;
    }
    return NULL;
}

static int measure(struct profile *p, const uint8_t *cache)
{
    uint8_t alpha[ROWS];
    struct layout art;
    unsigned most = 0;
    const uint8_t *data = cache && cache[BitmapCache_loaded]
                              ? bank_bitmap(RV_FIELD(cache + BitmapCache_bitmap,
                                                     Bitmap_pixels, const uint8_t *),
                                            &art)
                              : NULL;
    if (!data || art.height > ROWS ||
        !(art.depth == 32 || (art.depth == 8 && art.colors)))
        return 0;
    const uint8_t *row = data + art.pixels;
    int rows = (int)art.height;
    for (int y = 0; y < rows; y++, row += art.stride) {
        if (art.depth == 32)
            alpha[y] = row[3];
        else
            alpha[y] = *row < art.colors ? data[art.start + *row * 4u + 3] : 0;
        if (alpha[y] > most)
            most = alpha[y];
    }
    for (p->top = 0; p->top < rows && alpha[p->top] * 2u < most;)
        p->top++;
    for (p->bottom = p->top; p->bottom < rows && alpha[p->bottom] * 2u >= most;)
        p->bottom++;
    for (p->reflection = p->bottom; p->reflection < rows && !alpha[p->reflection];)
        p->reflection++;
    p->rows = rows;
    return most ? p->bottom - p->top : 0;
}

/* How far row y is from the end of the curve it belongs to; COLUMNS for a row
 * without one. The reflection begins with the bar's lower edge. */
static int curve_row(const struct profile *p, int y)
{
    if (y < p->top || y >= p->rows || (y >= p->bottom && y < p->reflection))
        return COLUMNS;
    if (y >= p->reflection)
        return y - p->reflection;
    return y - p->top < p->bottom - 1 - y ? y - p->top : p->bottom - 1 - y;
}

/* a * b / 255 without the division, which is a function call on this CPU. */
static unsigned share(unsigned a, unsigned b)
{
    unsigned product = a * b + 1;
    return (product + (product >> 8)) >> 8;
}

/* `inside` of 255 parts `bar`, the rest `below`. A colour counts by its alpha. */
static uint32_t mix(uint32_t bar, uint32_t below, unsigned inside)
{
    if (bar == below || !inside)
        return below;
    if (!(below >> 24))
        return (bar & 0xffffff) | share(bar >> 24, inside) << 24;
    unsigned a = (bar >> 24) * inside, b = (below >> 24) * (255 - inside);
    uint32_t out = (a + b) / 255 << 24;
    for (int shift = 0; shift < 24; shift += 8)
        out |= ((bar >> shift & 255) * a + (below >> shift & 255) * b) / (a + b)
               << shift;
    return out;
}

/* Cuts the ends to the curve. `again` is the second time in a draw: the pixels on
 * the curve are mixed already. */
static void round_ends(const void *view, int ends, int again)
{
    if (!drawn.rows)
        return;
    if (!again) {
        int half =
            measure(&profile, RV_FIELD(view, ProgressBar_empty_left_cache, uint8_t *)) /
            2;
        set_curve(radius < half ? radius : half);
    }
    for (int y = 0; y < drawn.rows; y++) {
        int from_end = curve_row(&profile, y);
        if (from_end >= curve_radius)
            continue;
        const uint8_t *inside = curve[from_end];
        for (int right = 0; right < 2; right++) {
            if (!(ends & (right ? RIGHT_END : LEFT_END)))
                continue;
            for (int x = 0; x < curve_radius && inside[x] != 255; x++) {
                uint32_t *pixel = end_pixel(&drawn, y, right, x);
                if (!again || !inside[x])
                    *pixel = mix(*pixel, under->at[y][right][x], inside[x]);
            }
        }
    }
}

/* Playback, volume and brightness repeat one bitmap, and so does scrubbing, the only
 * one with a knob. */
static uint32_t draw_bar(void *view, void *argument, const int32_t *clip,
                         const void *next)
{
    uint32_t tile = RV_FIELD(view, ProgressBar_empty_middle_resource, uint32_t);
    knob_drawn = 0;
    if (tile == RV_FIELD(view, ProgressBar_empty_left_resource, uint32_t) &&
        tile == RV_FIELD(view, ProgressBar_empty_right_resource, uint32_t))
        keep_ends(view);
    drawn_view = view;
    uint32_t result =
        rv_hook_next(next, (uint32_t)view, (uint32_t)argument, (uint32_t)clip, 0, 0, 0);
    drawn.rows = 0;
    return result;
}

static uint32_t draw_knob(const void *cache, const void *context, uint32_t source,
                          const int32_t *target, const void *next, uint32_t alpha)
{
    if (RV_FIELD(cache, BitmapCache_resource_id, uint32_t) ==
        RES_NowPlaying_ProgressBar_Scrub_Image) {
        int left = drawn.left, right = left + drawn.width;
        round_ends(drawn_view, LEFT_END | RIGHT_END, 0);
        knob_ends = (target[1] < left + curve_radius ? LEFT_END : 0) |
                    (target[3] > right - curve_radius ? RIGHT_END : 0);
        knob_drawn = 1;
    }
    return rv_hook_next(next, (uint32_t)cache, (uint32_t)context, source,
                        (uint32_t)target, alpha, 0);
}

/* The last step of a bar's draw. */
static uint32_t draw_marks(const void *view, const void *context, uint32_t bar,
                           const void *next)
{
    uint32_t result =
        rv_hook_next(next, (uint32_t)view, (uint32_t)context, bar, 0, 0, 0);
    if (!knob_drawn)
        round_ends(view, LEFT_END | RIGHT_END, 0);
    else if (RV_FIELD(view, ProgressBar_marker_count, uint32_t))
        round_ends(view, (LEFT_END | RIGHT_END) & ~knob_ends, 1);
    return result;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_slot, draw_bar),
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_Thumb_call, draw_knob),
    RV_HOOK_FILTER(RV_SITE_ProgressBar_DrawMarkers_slot, draw_marks),
};

/* All hooks, or none. */
void playback_bar_shape(int wanted_radius)
{
    radius = wanted_radius;
    if (radius && !under)
        under = rv_alloc(self, sizeof *under);
    int wanted = radius && under;
    unsigned done = hooked ? RV_COUNT(hooks) : 0;
    while (wanted && done < RV_COUNT(hooks) &&
           rv_hook_bind(self, &hooks[done]) == RV_OK)
        done++;
    hooked = wanted && done == RV_COUNT(hooks);
    while (!hooked && done)
        rv_hook_unbind(self, &hooks[--done]);
    if (!hooked) {
        rv_free(self, under);
        under = NULL;
    }
}
