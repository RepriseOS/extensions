/* SPDX-License-Identifier: GPL-3.0-only */

/* Where the scrubbing knob is drawn. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fixes/scrub_knob.c"

static uint8_t cache[256], context[128], view[8];
static int32_t target[4];
static int next_token, bar_token;
static const int32_t bounds[] = {0, 0, 28, 182};

void View_GetLocalBounds(void *v, int32_t *rect)
{
    assert(v == view);
    memcpy(rect, bounds, sizeof bounds);
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    if (next == &bar_token) {
        assert(a == (uint32_t)view && b == 3 && c == 4 && !d && !e && !f);
        return 8;
    }
    assert(next == &next_token && a == (uint32_t)cache && b == (uint32_t)context);
    assert(c == 3 && d == (uint32_t)target && e == 200 && !f);
    return 7;
}

static void check(int left, int right, int want)
{
    const int32_t at[] = {1, left, 15, right},
                  to[] = {1, want, 15, want + right - left};
    memcpy(target, at, sizeof target);
    assert(draw_knob(cache, context, 3, target, &next_token, 200) == 7);
    assert(!memcmp(target, to, sizeof target));
}

int main(void)
{
    /* A redraw of the right half of a bar 182 pixels wide at x 54 of its window. */
    RV_FIELD(context, GraphicsContext_origin_x, int32_t) = 54;
    RV_FIELD(context, GraphicsContext_clip_left, int32_t) = 145;
    RV_FIELD(context, GraphicsContext_clip_right, int32_t) = 236;
    assert(draw_bar(view, (void *)3, (const int32_t *)4, &bar_token) == 8);
    RV_FIELD(cache, BitmapCache_resource_id, uint32_t) =
        RES_NowPlaying_ProgressBar_Scrub_Image;
    check(-6, 7, 0);
    check(0, 13, 0);
    check(80, 93, 80);
    check(169, 182, 169);
    check(176, 189, 169);
    /* The caps of other bars stay. */
    RV_FIELD(cache, BitmapCache_resource_id, uint32_t) = 1;
    check(-6, 7, -6);
    puts("Scrubbing knob contracts passed");
    return 0;
}
