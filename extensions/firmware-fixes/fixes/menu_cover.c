/* SPDX-License-Identifier: GPL-3.0-only */

/* The cover behind a menu drifts by a quarter of a pixel at a time. For each
 * new cover Apple blends two pictures between whole pixels, and it converts
 * the window behind a slide to YUV. This runs both with faster loops. The
 * results are the same. */

#include "osos-2.0.5.h"
#include "../fix.h"
#include "menu_cover_loops.h"

enum { NO_BLEND = 2 };

/* Where the second pixel lies for each drift angle, in steps of 30 degrees. The
 * last one is ShowcaseAngle_None. */
static const uint8_t steps[] = {
    STEP_RIGHT,      STEP_DOWN_LEFT,  STEP_DOWN_LEFT, STEP_DOWN,      STEP_DOWN_RIGHT,
    STEP_DOWN_RIGHT, STEP_RIGHT,      STEP_DOWN_LEFT, STEP_DOWN_LEFT, STEP_DOWN,
    STEP_DOWN_RIGHT, STEP_DOWN_RIGHT, STEP_RIGHT,
};

/* Whether cover_blend takes the pixels of this bitmap. */
static int fits(const uint8_t *bitmap)
{
    const int32_t *bounds = (const int32_t *)(bitmap + Bitmap_bounds);
    int32_t width = bounds[3] - bounds[1], height = bounds[2] - bounds[0];
    return width >= 4 && !(width & 1) && height >= 2 &&
           !(RV_FIELD(bitmap, Bitmap_pixels, uint32_t) & 3);
}

/* `blend` is the weight of the second pixel: 0 for a quarter, 1 for three. The
 * last angle has no picture for 1. */
static void *on_step_bitmap(uint8_t *view, uint8_t *source, uint32_t buffer,
                            uint32_t blend, const void *next)
{
    uint32_t angle = view[BitmapShowcaseView_angle];
    uint16_t from_format = RV_FIELD(source, Bitmap_format, uint16_t);
    if (blend > 1 || angle >= sizeof steps - blend ||
        (from_format != BMapFormat_RGB565 && from_format != BMapFormat_Indexed16 &&
         from_format != BMapFormat_BGRA8888) ||
        !fits(source) || (uint32_t)BitmapShowcaseView_StepPixels[buffer & 1] & 3)
        return (void *)rv_hook_next(next, (uint32_t)view, (uint32_t)source, buffer,
                                    blend, 0, 0);
    /* Apple's bitmap without the blend. It holds the source's pixels only when
     * those had another format. */
    uint8_t *bitmap = (uint8_t *)rv_hook_next(next, (uint32_t)view, (uint32_t)source,
                                              buffer, NO_BLEND, 0, 0);
    if (!bitmap)
        return NULL;
    const int32_t *bounds = (const int32_t *)(bitmap + Bitmap_bounds);
    uint16_t *to = RV_FIELD(bitmap, Bitmap_pixels, uint16_t *);
    const uint16_t *from = from_format == BMapFormat_RGB565
                               ? RV_FIELD(source, Bitmap_pixels, const uint16_t *)
                               : to;
    cover_blend(from, to, bounds[3] - bounds[1], bounds[2] - bounds[0],
                (enum cover_step)steps[angle], (int)blend);
    return bitmap;
}

static void on_yuv_565(int width, int height, const uint16_t *pixels, uint8_t *y,
                       const void *next, uint8_t *u, uint8_t *v)
{
    if (!cover_yuv_565(width, height, pixels, y, u, v))
        rv_hook_next(next, (uint32_t)width, (uint32_t)height, (uint32_t)pixels,
                     (uint32_t)y, (uint32_t)u, (uint32_t)v);
}

static void on_yuv_8888(int width, int height, const uint32_t *pixels, uint8_t *y,
                        const void *next, uint8_t *u, uint8_t *v)
{
    if (!cover_yuv_8888(width, height, pixels, y, u, v))
        rv_hook_next(next, (uint32_t)width, (uint32_t)height, (uint32_t)pixels,
                     (uint32_t)y, (uint32_t)u, (uint32_t)v);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_BitmapShowcaseView_CreateStep_entry, on_step_bitmap),
    RV_HOOK_FILTER(RV_SITE_RGB565_ToYuv420_entry, on_yuv_565),
    RV_HOOK_FILTER(RV_SITE_BGRA8888_ToYuv420_entry, on_yuv_8888),
};

const struct fix menu_cover = FIX(hooks);
