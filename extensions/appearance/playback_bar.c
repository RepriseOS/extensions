/* SPDX-License-Identifier: GPL-3.0-only */

/* Round ends for Now Playing's bar. Apple draws it from one bitmap, repeated from
 * end to end, so artwork cannot round it. The bars with end caps of their own,
 * such as the video player's, keep them.
 *
 * The bar lies on a transparent part of its window. Once Apple has drawn it, the
 * pixels outside the curve get their alpha lowered. This comes after the chapter
 * marks and before the scrubbing knob, which stays whole. Apple draws marks last:
 * with a knob, the ends it does not touch are rounded a second time.
 *
 * A redraw may cover a part of the bar only. Each alpha is therefore set from the
 * row's alpha in the middle of the bar, and a second pass changes nothing. */

#include "playback_bar.h"
#include "corner.h"
#include "ext.h"
#include "list_rows.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"
#include "style.h"

enum {
    ROUNDED_RADIUS = 5,
    PILL_RADIUS = RVT_PLAYBACK_RADIUS_MAX, /* at most half the bar's height is used */
    SOLID = 128, /* the bar's own rows; its reflection is fainter */
    ROWS = 32,
    LEFT_END = 1,
    RIGHT_END = 2,
};

static int choice; /* the setting */
static int radius; /* on the screen; 0 is Apple's bar */
static int hooked;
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

/* The bar's rows: its own from `top` to `bottom`, then its reflection. */
struct profile {
    uint8_t alpha[ROWS];
    int top, bottom, reflection;
};
static struct profile profile; /* of this draw, read before the knob covers it */

static int measure(struct profile *p, const uint8_t *middle, uint32_t stride, int rows)
{
    for (int y = 0; y < rows; y++)
        p->alpha[y] = middle[(uint32_t)y * stride + 3];
    for (p->top = 0; p->top < rows && p->alpha[p->top] < SOLID;)
        p->top++;
    for (p->bottom = p->top; p->bottom < rows && p->alpha[p->bottom] >= SOLID;)
        p->bottom++;
    for (p->reflection = p->bottom; p->reflection < rows && !p->alpha[p->reflection];)
        p->reflection++;
    return p->bottom - p->top;
}

/* How far row y is from the end of the curve it belongs to. The reflection begins
 * with the bar's lower edge. */
static int curve_row(const struct profile *p, int y)
{
    if (y >= p->bottom)
        return y - p->reflection;
    if (y < p->top)
        return 0;
    return y - p->top < p->bottom - 1 - y ? y - p->top : p->bottom - 1 - y;
}

/* a * b / 255 without the division, which is a function call on this CPU. */
static unsigned share(unsigned a, unsigned b)
{
    unsigned product = a * b + 1;
    return (product + (product >> 8)) >> 8;
}

static void lower(uint8_t *alpha, unsigned to)
{
    if (*alpha > to)
        *alpha = (uint8_t)to;
}

static void round_ends(const void *context, int ends)
{
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    const int32_t *size = (const int32_t *)(bitmap + Bitmap_bounds);
    /* The clip is the view, in pixels of the bitmap. */
    const int32_t *bar = &RV_FIELD(context, GraphicsContext_clip_top, int32_t);
    int rows = bar[2] - bar[0], width = bar[3] - bar[1];
    if (RV_FIELD(bitmap, Bitmap_format, uint16_t) != BMapFormat_BGRA8888 || rows <= 0 ||
        rows > ROWS || width < 2 * ROWS || bar[0] < size[0] || bar[1] < size[1] ||
        bar[2] > size[2] || bar[3] > size[3])
        return;
    uint32_t stride = RV_FIELD(bitmap, Bitmap_stride, uint32_t);
    uint8_t *pixels = RV_FIELD(bitmap, Bitmap_pixels, uint8_t *);
    if (!pixels)
        return;
    pixels += (uint32_t)(bar[0] - size[0]) * stride + (uint32_t)(bar[1] - size[1]) * 4;
    struct profile *p = &profile;
    if (!knob_drawn) {
        int half = measure(p, pixels + width / 2 * 4, stride, rows) / 2;
        set_curve(radius < half ? radius : half);
    }
    int r = curve_radius;
    for (int y = 0; y < rows; y++, pixels += stride) {
        int from_end = curve_row(p, y);
        if (!p->alpha[y] || from_end >= r)
            continue;
        const uint8_t *inside = curve[from_end];
        for (int x = 0; x < r && inside[x] != 255; x++) {
            unsigned alpha = share(p->alpha[y], inside[x]);
            if (ends & LEFT_END)
                lower(pixels + x * 4 + 3, alpha);
            if (ends & RIGHT_END)
                lower(pixels + (width - 1 - x) * 4 + 3, alpha);
        }
    }
}

/* Playback, volume and scrubbing repeat one bitmap; only scrubbing has a knob. */
static uint32_t draw_knob(const void *cache, const void *context, uint32_t source,
                          const int32_t *target, const void *next, uint32_t alpha)
{
    if (RV_FIELD(cache, BitmapCache_resource_id, uint32_t) ==
        RES_NowPlaying_ProgressBar_Scrub_Image) {
        int32_t origin = RV_FIELD(context, GraphicsContext_origin_x, int32_t);
        int32_t left = RV_FIELD(context, GraphicsContext_clip_left, int32_t) - origin;
        int32_t right = RV_FIELD(context, GraphicsContext_clip_right, int32_t) - origin;
        round_ends(context, LEFT_END | RIGHT_END);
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
    uint32_t tile = RV_FIELD(view, ProgressBar_empty_middle_resource, uint32_t);
    int ends = LEFT_END | RIGHT_END;
    if (knob_drawn)
        ends =
            RV_FIELD(view, ProgressBar_marker_count, uint32_t) ? ends & ~knob_ends : 0;
    if (ends && tile == RV_FIELD(view, ProgressBar_empty_left_resource, uint32_t) &&
        tile == RV_FIELD(view, ProgressBar_empty_right_resource, uint32_t))
        round_ends(context, ends);
    knob_drawn = 0;
    return result;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_Thumb_call, draw_knob),
    RV_HOOK_FILTER(RV_SITE_ProgressBar_DrawMarkers_slot, draw_marks),
};

void playback_bar_set(int value)
{
    choice = value;
}

static int wanted_radius(void)
{
    switch (choice) {
    case BAR_THEME:
        return style_playback_radius();
    case BAR_ROUNDED:
        return ROUNDED_RADIUS;
    case BAR_PILL:
        return PILL_RADIUS;
    default:
        return 0;
    }
}

/* Both hooks, or none. */
void playback_bar_follow(void)
{
    radius = wanted_radius();
    unsigned done = hooked ? RV_COUNT(hooks) : 0;
    while (radius && done < RV_COUNT(hooks) &&
           rv_hook_bind(self, &hooks[done]) == RV_OK)
        done++;
    hooked = radius && done == RV_COUNT(hooks);
    while (!hooked && done)
        rv_hook_unbind(self, &hooks[--done]);
    knob_drawn = 0;
}
