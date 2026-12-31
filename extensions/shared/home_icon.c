/* SPDX-License-Identifier: GPL-3.0-only */

/* A home screen row's picture in the style of Apple's sync screens: a symbol on an
 * orange disc. Both are in every iPod's firmware, but a pane shows only the assets of
 * the extension. So the asset holds the place: whenever the core has decoded it anew
 * and hands it to the OS, disc and symbol are drawn over it. Without them as they are
 * known here, the asset itself shows. A theme that has a picture of its own for the
 * row keeps it. */

#include "home_icon.h"
#include "osos-2.0.5.h"
#include "rv_api.h"

enum {
    SIDE = 119,
    MARKED = 4, /* pixels */
    DISC = 112, /* RES_DiskModeImage_SyncIcon */
    DISC_AT = 3,
};

static int is_square(const uint8_t *picture, int32_t side)
{
    const int32_t *bounds = (const int32_t *)(picture + BMap_bounds);
    return !bounds[0] && !bounds[1] && bounds[2] == side && bounds[3] == side;
}

static uint32_t format(const uint8_t *picture)
{
    return RV_FIELD(picture, BMap_format, uint16_t);
}

static int is_place(const uint8_t *picture, uint32_t mark)
{
    if (format(picture) != BMapFormat_BGRA8888 || !is_square(picture, SIDE) ||
        RV_FIELD(picture, BMap_stride, uint16_t) != SIDE * 4)
        return 0;
    for (uint32_t x = 0; x < MARKED; x++)
        if (picture[BMap_payload + 4 * x + 3] != mark + x)
            return 0;
    return 1;
}

static int is_known(const uint8_t *picture, int32_t side)
{
    if (!picture || !is_square(picture, side))
        return 0;
    uint32_t kind = format(picture);
    return kind == BMapFormat_Mask4 || kind == BMapFormat_Mask8 ||
           kind == BMapFormat_Indexed8 || kind == BMapFormat_Indexed16 ||
           kind == BMapFormat_BGRA8888;
}

/* Blue, green, red and alpha. A mask is black, as on Apple's screens. */
static uint32_t color_at(const uint8_t *line, uint32_t x, uint32_t kind,
                         const uint32_t *palette)
{
    switch (kind) {
    case BMapFormat_Mask4:
        return (x & 1 ? line[x / 2] & 15u : line[x / 2] >> 4) * 17u << 24;
    case BMapFormat_Mask8:
        return (uint32_t)line[x] << 24;
    case BMapFormat_Indexed8:
        return palette[line[x]];
    case BMapFormat_Indexed16:
        return palette[((const uint16_t *)line)[x]];
    default:
        return ((const uint32_t *)line)[x];
    }
}

/* `over` on `under`, with the colours not multiplied by the alpha. */
static uint32_t blend(uint32_t under, uint32_t over)
{
    uint32_t alpha = over >> 24, rest = (under >> 24) * (255 - alpha) / 255;
    if (!alpha)
        return under;
    if (!rest)
        return over;
    uint32_t sum = alpha + rest, result = sum << 24;
    for (uint32_t shift = 0; shift < 24; shift += 8)
        result |= ((over >> shift & 255) * alpha + (under >> shift & 255) * rest) / sum
                  << shift;
    return result;
}

static void draw_over(uint32_t *place, const uint8_t *picture, uint32_t side,
                      uint32_t left, uint32_t top)
{
    uint32_t kind = format(picture);
    const uint32_t *palette = (const uint32_t *)(picture + BMap_palette);
    const uint8_t *line = picture + BMap_payload;
    if (kind == BMapFormat_Indexed8 || kind == BMapFormat_Indexed16)
        line = (const uint8_t *)(palette + RV_FIELD(picture, BMap_colors, uint32_t));
    uint32_t *to = place + top * SIDE + left;
    for (uint32_t y = 0; y < side;
         y++, to += SIDE, line += RV_FIELD(picture, BMap_stride, uint16_t))
        for (uint32_t x = 0; x < side; x++)
            to[x] = blend(to[x], color_at(line, x, kind, palette));
}

void home_icon_draw(const struct home_icon *icon, uint32_t type, const uintptr_t *out)
{
    uint8_t *picture = type == Property_Bitmap ? (uint8_t *)*out : NULL;
    if (!picture || !is_place(picture, icon->mark))
        return;
    void *service = UI_GetResourceService();
    const uint8_t *disc =
        ResourceService_GetBitmap(service, RES_DiskModeImage_SyncIcon);
    const uint8_t *symbol = ResourceService_GetBitmap(service, icon->symbol);
    if (!is_known(disc, DISC) || !is_known(symbol, icon->side))
        return;
    uint32_t *place = (uint32_t *)(picture + BMap_payload);
    for (uint32_t i = 0; i < SIDE * SIDE; i++)
        place[i] = 0;
    draw_over(place, disc, DISC, DISC_AT, DISC_AT);
    draw_over(place, symbol, icon->side, icon->left, icon->top);
}
