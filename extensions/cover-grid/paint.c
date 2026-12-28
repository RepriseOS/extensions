/* SPDX-License-Identifier: GPL-3.0-only */

#include "paint.h"
#include "geometry.h"
#include "scale.h"
#include "osos-2.0.5.h"
#include "rv_canvas.h"
#include <stddef.h>

const uint8_t *stock_bitmap(uint32_t id)
{
    return ResourceService_GetBitmap(UI_GetResourceService(), id);
}

int bmap_width(const uint8_t *bmap)
{
    const int32_t *bounds = (const int32_t *)(bmap + BMap_bounds);
    return bounds[3] - bounds[1];
}

int bmap_height(const uint8_t *bmap)
{
    const int32_t *bounds = (const int32_t *)(bmap + BMap_bounds);
    return bounds[2] - bounds[0];
}

int rect_inside(const struct rv_rect *clip, int x, int y, int width, int height)
{
    return x >= clip->x && y >= clip->y && x + width <= clip->x + clip->width &&
           y + height <= clip->y + clip->height;
}

int meets(const struct rv_rect *clip, int x, int y, int width, int height)
{
    return width > 0 && height > 0 && x < clip->x + clip->width &&
           x + width > clip->x && y < clip->y + clip->height && y + height > clip->y;
}

void fill(int x, int y, int width, int height, rv_color color)
{
    struct rv_rect rect = {(int16_t)x, (int16_t)y, (int16_t)width, (int16_t)height};
    if (width > 0 && height > 0)
        rv_gfx_fill(&rect, color);
}

void frame(int x, int y, int width, int height, int thickness, rv_color color)
{
    fill(x, y, width, thickness, color);
    fill(x, y + height - thickness, width, thickness, color);
    fill(x, y + thickness, thickness, height - 2 * thickness, color);
    fill(x + width - thickness, y + thickness, thickness, height - 2 * thickness,
         color);
}

void shadow(int x, int y, int width, int height)
{
    static const uint8_t alpha[GRID_SHADOW] = {72, 38, 14};
    for (int d = GRID_SHADOW; d >= 1; d--)
        frame(x - d, y - d + 1, width + 2 * d, height + 2 * d, 1,
              (rv_color)alpha[d - 1] << 24);
}

static struct {
    uint16_t format, reserved, stride;
    uint8_t depth, reserved2;
    int32_t bounds[4]; /* top, left, bottom, right */
    uint32_t bytes, pixels[STRIP_PIXELS];
} block;

_Static_assert(offsetof(__typeof__(block), stride) == BMap_stride, "BMap");
_Static_assert(offsetof(__typeof__(block), depth) == BMap_depth, "BMap");
_Static_assert(offsetof(__typeof__(block), bounds) == BMap_bounds, "BMap");
_Static_assert(offsetof(__typeof__(block), bytes) == BMap_payload_bytes, "BMap");
_Static_assert(offsetof(__typeof__(block), pixels) == BMap_payload, "BMap");

uint32_t *strip(int width, int rows)
{
    block.format = BMapFormat_BGRA8888;
    block.stride = (uint16_t)(width * 4);
    block.depth = 32;
    block.bounds[2] = rows;
    block.bounds[3] = width;
    block.bytes = (uint32_t)(width * rows * 4);
    return block.pixels;
}

void strip_draw(int x, int y, int rows)
{
    rv_gfx_bmap_rows(x, y, &block, rows, 0);
}

void strip_fill(uint32_t *out, const uint16_t *in, int count, uint32_t keep)
{
    static struct tones tones;
    static uint32_t ready; /* what `tones` keeps, plus 1 */
    if (ready != keep + 1) {
        tones_init(&tones, keep);
        ready = keep + 1;
    }
    widen(out, in, count, &tones);
}

void draw_cover(const struct rv_rect *clip, int x, int y, const void *bmap, int side,
                int rows, uint32_t keep)
{
    const uint16_t *in = (const uint16_t *)((const uint8_t *)bmap + BMap_payload);
    int left = clip->x > x ? clip->x - x : 0, top = clip->y > y ? clip->y - y : 0;
    int right = clip->x + clip->width - x, bottom = clip->y + clip->height - y;
    int width = (right < side ? right : side) - left;
    if (bottom < rows)
        rows = bottom;
    if (width <= 0)
        return;
    int pitch = RV_CANVAS_BMAP_PITCH(side), most = STRIP_PIXELS / width;
    for (int first = top; first < rows; first += most) {
        int part = rows - first < most ? rows - first : most;
        uint32_t *out = strip(width, part);
        for (int row = 0; row < part; row++)
            strip_fill(out + row * width, in + (first + row) * pitch + left, width,
                       keep);
        strip_draw(x + left, y + first, part);
    }
}

static int thumb_art(const uint8_t **top, const uint8_t **centre,
                     const uint8_t **bottom)
{
    *top = stock_bitmap(RES_System_ScrollbarTop_Image);
    *centre = stock_bitmap(RES_System_ScrollbarCenter_Image);
    *bottom = stock_bitmap(RES_System_ScrollbarBottom_Image);
    return *top && *centre && *bottom;
}

uint32_t scrollbar_alpha(uint32_t ms)
{
    if (ms < SCROLLBAR_HOLD_MS)
        return 255;
    if (ms >= SCROLLBAR_HOLD_MS + SCROLLBAR_FADE_MS)
        return 0;
    return 255 - (ms - SCROLLBAR_HOLD_MS) * 255 / SCROLLBAR_FADE_MS;
}

int scrollbar_width(void)
{
    const uint8_t *art = stock_bitmap(RES_System_ScrollbarCenter_Image);
    return art ? bmap_width(art) : 0;
}

int scrollbar_caps(void)
{
    const uint8_t *top, *centre, *bottom;
    return thumb_art(&top, &centre, &bottom) ? bmap_height(top) + bmap_height(bottom)
                                             : 0;
}

/* Caps and a tiled centre. */
void scrollbar_thumb(const struct rv_rect *clip, int right, int y0, int y1,
                     uint8_t alpha)
{
    const uint8_t *top, *centre, *bottom;
    if (!thumb_art(&top, &centre, &bottom))
        return;
    int width = bmap_width(centre), x = right - width;
    if (!meets(clip, x, y0, width, y1 - y0))
        return;
    int top_rows = bmap_height(top), centre_rows = bmap_height(centre),
        bottom_rows = bmap_height(bottom), end = y1 - bottom_rows;
    rv_gfx_bmap_rows_blend(x, y0, top, top_rows, alpha);
    for (int y = y0 + top_rows; y < end; y += centre_rows)
        rv_gfx_bmap_rows_blend(x, y, centre,
                               end - y < centre_rows ? end - y : centre_rows, alpha);
    rv_gfx_bmap_rows_blend(x, end, bottom, bottom_rows, alpha);
}
