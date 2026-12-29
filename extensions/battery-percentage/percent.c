/* SPDX-License-Identifier: GPL-3.0-only */

#include "percent.h"
#include "osos-2.0.5.h"
#include <stddef.h>

enum {
    SAMPLE_X = 270,
    SAMPLE_Y = 10,
};

static uint16_t u16_le(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint32_t u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static int luminance_rgb(unsigned r, unsigned g, unsigned b)
{
    return (int)((54u * r + 183u * g + 19u * b) >> 8);
}

static int luminance_argb(uint32_t c)
{
    return luminance_rgb((c >> 16) & 255u, (c >> 8) & 255u, c & 255u);
}

static int abs_diff(int a, int b)
{
    return a >= b ? a - b : b - a;
}

void battery_percent_format(int percent, int show_symbol, char out[8])
{
    unsigned pos = 0;
    if (percent < 0 || percent > 100) {
        out[0] = '\0';
        return;
    }
    if (percent >= 100) {
        out[pos++] = '1';
        out[pos++] = '0';
        out[pos++] = '0';
    } else if (percent >= 10) {
        out[pos++] = (char)('0' + (unsigned)percent / 10);
        out[pos++] = (char)('0' + (unsigned)percent % 10);
    } else {
        out[pos++] = (char)('0' + percent);
    }
    if (show_symbol)
        out[pos++] = '%';
    out[pos] = '\0';
}

int battery_glyph_mask(const uint8_t *bgra, uint8_t *mask, int width, int height,
                       const uint8_t *edges, unsigned count, int *top)
{
    if (!count)
        return 0;

    int first = height, last = -1;
    for (unsigned i = 0; i < count; i++) {
        if (edges[i + 1] > width)
            return 0;

        int has_ink = 0;
        for (int y = 0; y < height; y++) {
            for (int x = edges[i]; x < edges[i + 1]; x++) {
                int pos = y * width + x;
                mask[pos] = 255 - bgra[pos * 4 + 2];
                if (mask[pos] < 32)
                    continue;
                has_ink = 1;
                if (y < first)
                    first = y;
                if (y > last)
                    last = y;
            }
        }
        if (!has_ink)
            return 0;
    }
    *top = first;
    return last - first + 1;
}

int battery_percent_engraved(uint32_t view_id, uint32_t background)
{
    return view_id == RES_StatusBarWhite_Battery && luminance_argb(background) >= 128;
}

int battery_percent_baseline(int view_h, int ink_h, int cap_above)
{
    if (ink_h <= 0 || cap_above <= 0)
        return view_h > 2 ? view_h - 2 : view_h;
    return (view_h - ink_h) / 2 + cap_above;
}

int battery_percent_intersect_rect(int32_t dst[4], const int32_t clip[4])
{
    if (clip[0] > dst[0])
        dst[0] = clip[0];
    if (clip[1] > dst[1])
        dst[1] = clip[1];
    if (clip[2] < dst[2])
        dst[2] = clip[2];
    if (clip[3] < dst[3])
        dst[3] = clip[3];
    return dst[0] < dst[2] && dst[1] < dst[3];
}

static int sample_bmap_luminance(const uint8_t *bmap)
{
    if (!bmap)
        return -1;
    uint16_t raw_fmt = u16_le(bmap + BMap_format);
    uint16_t fmt = (uint16_t)(raw_fmt & ~BMapFormat_ByteSwapped);
    uint16_t stride = u16_le(bmap + BMap_stride);
    int32_t top = (int32_t)u32_le(bmap + BMap_bounds + Rect_top);
    int32_t left = (int32_t)u32_le(bmap + BMap_bounds + Rect_left);
    int32_t h = (int32_t)u32_le(bmap + BMap_bounds + Rect_bottom) - top;
    int32_t w = (int32_t)u32_le(bmap + BMap_bounds + Rect_right) - left;
    if (w <= 0 || h <= 0 || !stride)
        return -1;
    int32_t x = SAMPLE_X < w ? SAMPLE_X : w - 1;
    int32_t y = SAMPLE_Y < h ? SAMPLE_Y : h / 2;
    const uint8_t *payload = bmap + BMap_payload;
    enum { palette_offset = BMap_palette - BMap_payload };
    _Static_assert(BMap_colors == BMap_payload, "indexed bitmap color count");

    if (fmt == BMapFormat_Indexed8) {
        uint32_t colors = u32_le(payload);
        if (!colors || colors > 256u)
            return -1;
        uint8_t idx = payload[palette_offset + colors * 4u + (uint32_t)y * stride + (uint32_t)x];
        if (idx >= colors)
            return -1;
        const uint8_t *bgra = payload + palette_offset + (uint32_t)idx * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    if (fmt == BMapFormat_Indexed16) {
        uint32_t colors = u32_le(payload);
        if (!colors || colors > 65536u)
            return -1;
        const uint8_t *p =
            payload + palette_offset + colors * 4u + (uint32_t)y * stride + (uint32_t)x * 2u;
        uint16_t idx = u16_le(p);
        if (raw_fmt & BMapFormat_ByteSwapped)
            idx = (uint16_t)((idx >> 8) | (idx << 8));
        if (idx >= colors)
            return -1;
        const uint8_t *bgra = payload + palette_offset + (uint32_t)idx * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    if (fmt == BMapFormat_RGB565) {
        uint16_t px = u16_le(payload + (uint32_t)y * stride + (uint32_t)x * 2u);
        if (raw_fmt & BMapFormat_ByteSwapped)
            px = (uint16_t)((px >> 8) | (px << 8));
        unsigned r = ((px >> 11) & 31u) * 255u / 31u;
        unsigned g = ((px >> 5) & 63u) * 255u / 63u;
        unsigned b = (px & 31u) * 255u / 31u;
        return luminance_rgb(r, g, b);
    }
    if (fmt == BMapFormat_BGRA8888) {
        const uint8_t *bgra = payload + (uint32_t)y * stride + (uint32_t)x * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    return -1;
}

uint32_t battery_percent_dark_bar_color(const uint8_t *bmap, uint32_t text_color,
                                        uint32_t bg_color)
{
    int bar_lum = sample_bmap_luminance(bmap);
    if (bar_lum < 0 || bar_lum < 128)
        return BATTERY_DARK_BAR_STOCK_TEXT;
    int text_lum = luminance_argb(text_color);
    int bg_lum = luminance_argb(bg_color);
    return abs_diff(text_lum, bar_lum) >= abs_diff(bg_lum, bar_lum) ? text_color
                                                                    : bg_color;
}
