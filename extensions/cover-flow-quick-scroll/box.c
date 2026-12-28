/* SPDX-License-Identifier: GPL-3.0-only */

/* The box is the one of Apple's lists: its picture, its font, its colour and its picture
 * for digits. Apple's drawing code needs 32 bits for a pixel here, so the part of the
 * picture behind the box is drawn on as a copy. That code is slow for a picture with
 * transparent parts. It draws the box once, and each frame blends the result. */

#include "box.h"
#include "blend.h"
#include "ext.h"
#include "labels.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

enum {
    YEAR_WIDTH = 124, /* as in the lists of Library Sorting */
    MIDDLE = 103,     /* of the front cover */
    MOST_HEIGHT = 120,
    TEXT_END = 3,
};

struct size {
    int width, height;
};

static uint8_t *copy;   /* a BMap, then `glass` */
static uint32_t *glass; /* the empty box: its colours on black, and its opacity */
static struct size copy_size;

static const uint8_t *image(uint32_t id, struct size *size)
{
    uint32_t bytes = 0;
    const uint8_t *bmap =
        ResourceBank_GetResource(UI_GetResourceBank(), Resource_BMap, id, &bytes);
    if (!bmap || bytes < BMap_payload)
        return NULL;
    const int32_t *bounds = (const int32_t *)(const void *)(bmap + BMap_bounds);
    size->width = bounds[Rect_right / 4] - bounds[Rect_left / 4];
    size->height = bounds[Rect_bottom / 4] - bounds[Rect_top / 4];
    return bmap;
}

static int fits(struct size size)
{
    return copy && copy_size.width == size.width && copy_size.height == size.height;
}

static int make_copy(struct size size)
{
    box_free();
    uint32_t bytes = (uint32_t)(size.width * size.height) * 4;
    copy = rv_alloc(self, BMap_payload + 2 * bytes);
    if (!copy)
        return 0;
    glass = (uint32_t *)(void *)(copy + BMap_payload + bytes);
    copy_size = size;
    memset(copy, 0, BMap_payload);
    RV_FIELD(copy, BMap_format, uint16_t) = BMapFormat_BGRA8888;
    RV_FIELD(copy, BMap_stride, uint16_t) = (uint16_t)(size.width * 4);
    RV_FIELD(copy, BMap_depth, uint8_t) = 32;
    RV_FIELD(copy, BMap_bounds + Rect_bottom, int32_t) = size.height;
    RV_FIELD(copy, BMap_bounds + Rect_right, int32_t) = size.width;
    RV_FIELD(copy, BMap_payload_bytes, uint32_t) = bytes;
    return 1;
}

void box_free(void)
{
    if (copy)
        rv_free(self, copy);
    copy = NULL;
}

static uint32_t *copy_pixels(void)
{
    return (uint32_t *)(void *)(copy + BMap_payload);
}

static void *text_view(void)
{
    void *owner = RV_FIELD(UI_GetLayoutManager(), LayoutManager_template_owner, void *);
    void *view = owner ? UI_FindTemplateView(owner, RES_QuickScroll_Template) : NULL;
    return view ? View_FindViewById(view, RES_QuickScroll_Text) : NULL;
}

/* Draws the picture `bmap` in the middle of the copy, stretched to `width` by repeating
 * its middle column. */
static void draw_image(void *context, const uint8_t *bmap, struct size size, int width)
{
    uint32_t bitmap[Bitmap_bytes / 4], source[GraphicsContext_bytes / 4];
    Bitmap_Construct(bitmap);
    GraphicsContext_InitFromBitmapResource(source, bitmap, bmap);
    int half = size.width / 2, more = width - size.width;
    int left = (copy_size.width - width) / 2,
        top = (copy_size.height - size.height) / 2;
    for (int x = 0; x < width;) {
        int from = x < half ? 0 : x < half + more ? half : x - more;
        int count = x < half ? half : x < half + more ? 1 : width - x;
        const int32_t part[4] = {0, from, size.height, from + count};
        const int32_t place[4] = {top, left + x, top + size.height, left + x + count};
        GraphicsContext_CopyRect(context, source, part, place, 255, NULL);
        x += count;
    }
    GraphicsContext_Destroy(source);
    Bitmap_Destroy(bitmap);
}

/* What black and white become behind the box gives its colours and its opacity. */
static void make_glass(void *context, const uint8_t *back, struct size size)
{
    int pixels = copy_size.width * copy_size.height;
    uint32_t *drawn = copy_pixels();
    for (int i = 0; i < pixels; i++)
        drawn[i] = 0xff000000;
    draw_image(context, back, size, copy_size.width);
    for (int i = 0; i < pixels; i++) {
        glass[i] = drawn[i] & 0xffffff;
        drawn[i] = 0xffffffff;
    }
    draw_image(context, back, size, copy_size.width);
    for (int i = 0; i < pixels; i++) {
        /* The least of the three, so that no colour is above the opacity. */
        uint32_t through = 255;
        for (int shift = 0; shift < 24; shift += 8) {
            uint32_t part = (drawn[i] >> shift & 255) - (glass[i] >> shift & 255);
            if (part < through)
                through = part;
        }
        glass[i] |= (255 - through) << 24;
    }
}

static void draw_text(void *context, uint32_t label)
{
    char text[5] = {(char)label};
    if (label >= LABEL_YEAR)
        for (uint32_t i = 4, year = label - LABEL_YEAR; i--; year /= 10)
            text[i] = (char)('0' + year % 10);
    int width = GraphicsContext_MeasureUtf8(context, text);
    int ascent = GraphicsContext_GetFontAscent(context);
    GraphicsContext_SetDrawMode(context, GraphicsDrawMode_Text);
    /* The rule of Apple's text view, which ends above the edge of the box. */
    GraphicsContext_SetTextPen(context, (copy_size.width - width + 1) / 2,
                               (copy_size.height - TEXT_END + ascent) / 2);
    GraphicsContext_DrawUtf8(context, text);
}

void box_draw(uint16_t *picture, uint32_t label)
{
    struct size size, digits_size;
    const uint8_t *back = image(RES_System_QuickScroll_Image, &size), *digits = NULL;
    const uint8_t *view = text_view();
    if (!back || !view || label == LABEL_NONE || size.width < 2 || size.height < 1 ||
        size.width > YEAR_WIDTH || size.height > MOST_HEIGHT)
        return;
    if (label == LABEL_DIGITS) {
        digits = image(RES_System_QuickScroll_123_Image, &digits_size);
        if (!digits || digits_size.width > size.width ||
            digits_size.height > size.height)
            return;
    }
    struct size wanted = {label >= LABEL_YEAR ? YEAR_WIDTH : size.width, size.height};
    int first = !fits(wanted);
    if (first && !make_copy(wanted))
        return;
    picture +=
        (MIDDLE - wanted.height / 2) * SCREEN_WIDTH + (SCREEN_WIDTH - wanted.width) / 2;
    uint32_t bitmap[Bitmap_bytes / 4], context[GraphicsContext_bytes / 4];
    Bitmap_Construct(bitmap);
    GraphicsContext_InitFromBitmapResource(context, bitmap, copy);
    if (first)
        make_glass(context, back, size);
    blend_in(copy_pixels(), glass, picture, copy_size.width, copy_size.height);
    GraphicsContext_SetColor(context, view + TextView_color);
    if (digits) {
        /* It is a mask. Only its shape takes the colour. */
        GraphicsContext_SetDrawMode(context, GraphicsDrawMode_Text);
        draw_image(context, digits, digits_size, digits_size.width);
    } else {
        GraphicsContext_SetFont(
            context, (const uint32_t *)(const void *)(view + TextView_context +
                                                      GraphicsContext_font));
        draw_text(context, label);
    }
    GraphicsContext_Destroy(context);
    Bitmap_Destroy(bitmap);
    blend_out(picture, copy_pixels(), copy_size.width, copy_size.height);
}
