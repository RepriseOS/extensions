/* SPDX-License-Identifier: GPL-3.0-only */

/* Round corners in Apple's lists. The rounded selection bar keeps SIDE_GAP
 * from the sides of its list and END_GAP from the top and bottom. The rows get
 * lower by a pixel or two, so a list still shows nine, five or four of them.
 * The scroll bar becomes narrow enough for the gap beside the bar.
 *
 * A list draws every plain row with one view and the highlighted one with
 * another. Both hold a box of cells per row style. Their layout constraints
 * change here. Each changed value has one stock value, so another shape or
 * Apple's rows can follow at any time. The filter on UI_ApplyInstanceResources
 * is there because the VLyt of a screen sets a list's edges again.
 *
 * Pictures in tall rows are 55 pixels wide. Beside a rounded bar they are drawn
 * 44 wide, inside the bar. */

#include "list_rows.h"
#include "corner.h"
#include "ext.h"
#include "glass.h"
#include "glass_views.h"
#include "look.h"
#include "osos-2.0.5.h"
#include "picture_row.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"
#include "style.h"

enum {
    SIDE_GAP = 4,
    END_GAP = 3,
    SCROLL_BAR_WIDTH = SIDE_GAP - 2, /* a pixel free on each side */
    SCROLL_BAR_FIRST = 2,            /* its first column of Apple's pictures */
    ROUNDED_BAR_RADIUS = 6,
    PILL_BAR_RADIUS = 11,
    TALL_RADIUS_MAX = 10,
    PICTURE = 55,
    PICTURE_SMALL = 44,
    PICTURE_INSET = 4,
    LINE_START = 5, /* a separator line without a picture starts with the text */
    LINE_END = 6,
    DEPTH = 8, /* of a list below the view of its screen */
};

const rv_text_id selection_bar_labels[BARS] = {
    RV_TEXT(theme), RV_TEXT(selection_bar, square), RV_TEXT(selection_bar, rounded),
    RV_TEXT(selection_bar, pill)};
const rv_text_id selection_bar_captions[BARS] = {
    RV_TEXT(covers, use_theme_default), RV_TEXT(selection_bar, places),
    RV_TEXT(selection_bar, places), RV_TEXT(selection_bar, places)};

static int bar_choice;      /* the setting */
static int bar_radius;      /* on the screen; 0 is Apple's bar */
static int picture_radius;  /* of the pictures in tall rows */
static int text_inset;      /* how far text moves in beside the corners */
static int in_rounded_list; /* a list with these rows is drawing one */
static int glass_is_bar;    /* the bar is glass */

#define WORD(view, offset) RV_FIELD(view, View_constraints + (offset), int32_t)

/* The firmware's heap ends within the 64 MB of memory. */
static int in_heap(const void *at)
{
    return (uint32_t)at - OSOS_NATIVE_HEAP_BASE < DRAM_END - OSOS_NATIVE_HEAP_BASE &&
           !((uint32_t)at & 3);
}

/* An object of the firmware's: its method table lies below the heap. */
static int is_view(const void *view)
{
    return in_heap(view) &&
           RV_FIELD(view, 0, uint32_t) - DRAM_BASE < OSOS_NATIVE_HEAP_BASE - DRAM_BASE;
}

static int is_a(const void *view, void *const *vtable)
{
    return is_view(view) && RV_FIELD(view, 0, void *const *) == vtable;
}

/* Only a view that looks for others below itself has children. A plain one is
 * smaller, and other memory lies where its count would be. */
static unsigned children(const void *view)
{
    void *const *methods = RV_FIELD(view, 0, void *const *);
    if (methods[View_find_view_method / 4] != (const void *)View_FindViewById)
        return 0;
    unsigned count = RV_FIELD(view, View_child_count, uint32_t);
    return in_heap(RV_FIELD(view, View_child_items, void *)) ? count : 0;
}

static void *child(const void *view, unsigned i)
{
    return RV_FIELD(view, View_child_items, void **)[i];
}

static void put(void *view, uint32_t offset, int32_t value)
{
    if (WORD(view, offset) == value)
        return;
    WORD(view, offset) = value;
    View_RequestLayout(view);
}

/* An edge that is 0 in Apple's layout and at most `most` from it here. */
static void inset(void *view, uint32_t offset, int most, int value)
{
    int now = WORD(view, offset);
    if (offset == ViewConstraints_right_offset ||
        offset == ViewConstraints_bottom_offset) {
        now = -now;
        if (now >= 0 && now <= most)
            put(view, offset, -value);
    } else if (now >= 0 && now <= most) {
        put(view, offset, value);
    }
}

/* Row heights that keep nine, five and four rows in a list 2 x END_GAP shorter. */
static const uint8_t row_heights[][2] = {{24, 23}, {44, 42}, {55, 53}};

/* The stock height of a box of cells, 0 for any other view. */
static int row_height(void *view)
{
    if (RV_FIELD(view, View_constraints + ViewConstraints_bottom_mode, uint32_t) !=
        ViewEdgeMode_Height)
        return 0;
    for (unsigned i = 0; i < RV_COUNT(row_heights); i++)
        for (unsigned k = 0; k < 2; k++)
            if (WORD(view, ViewConstraints_bottom_offset) == row_heights[i][k]) {
                put(view, ViewConstraints_bottom_offset, row_heights[i][!!bar_radius]);
                return row_heights[i][0];
            }
    return 0;
}

static int is_line(void *cell)
{
    return RV_FIELD(cell, View_constraints + ViewConstraints_top_mode, uint32_t) ==
               ViewEdgeMode_Height &&
           WORD(cell, ViewConstraints_top_offset) == 1;
}

/* A line starts where the picture or the text does. Its left edge follows the
 * picture's right one where the box has a picture. */
static void shape_line(void *cell, int height)
{
    int beside = RV_FIELD(cell, View_constraints + ViewConstraints_left_reference,
                          uint32_t) != 0;
    int start = beside              ? -PICTURE_SMALL
                : height == PICTURE ? PICTURE_INSET - text_inset
                                    : LINE_START;
    put(cell, ViewConstraints_left_offset, bar_radius ? start : 0);
    put(cell, ViewConstraints_right_offset, bar_radius ? -LINE_END : 0);
}

/* A picture's cell takes its size from the picture. In a rounded bar it gets a
 * fixed one. */
static void shape_picture(void *cell)
{
    uint32_t *c = &RV_FIELD(cell, View_constraints, uint32_t);
    uint32_t *right = c + ViewConstraints_right_mode / 4,
             *bottom = c + ViewConstraints_bottom_mode / 4;
    int natural =
        *right == ViewEdgeMode_ContentWidth && *bottom == ViewEdgeMode_ContentHeight;
    int fixed = *right == ViewEdgeMode_Width && *bottom == ViewEdgeMode_Height &&
                WORD(cell, ViewConstraints_right_offset) == PICTURE_SMALL;
    if (!natural && !fixed)
        return;
    *right = bar_radius ? ViewEdgeMode_Width : ViewEdgeMode_ContentWidth;
    *bottom = bar_radius ? ViewEdgeMode_Height : ViewEdgeMode_ContentHeight;
    WORD(cell, ViewConstraints_right_offset) =
        WORD(cell, ViewConstraints_bottom_offset) = bar_radius ? PICTURE_SMALL : 0;
    WORD(cell, ViewConstraints_top_offset) = bar_radius ? PICTURE_INSET : 0;
    WORD(cell, ViewConstraints_left_offset) =
        bar_radius ? PICTURE_INSET - text_inset : 0;
    View_RequestLayout(cell);
}

/* The highlighted title scrolls when it is long. Its left padding would let it
 * run past the corners. */
enum { TITLE_PADDING = 5, TITLE_PADDING_ROUND = 2 };

static void shape_title(void *cell)
{
    int32_t *padding = &RV_FIELD(cell, MarqueeTextView_padding, int32_t);
    int wanted = bar_radius ? TITLE_PADDING_ROUND : TITLE_PADDING;
    if ((*padding != TITLE_PADDING && *padding != TITLE_PADDING_ROUND) ||
        *padding == wanted)
        return;
    WORD(cell, ViewConstraints_left_offset) += *padding - wanted;
    *padding = wanted;
    View_RequestLayout(cell);
}

/* One row style: its height, then its cells. */
static void shape_box(void *box)
{
    int height = row_height(box);
    if (!height)
        return;
    for (unsigned i = 0; i < children(box); i++) {
        void *cell = child(box, i);
        if (!is_view(cell))
            continue;
        const uint32_t *c = &RV_FIELD(cell, View_constraints, uint32_t);
        /* In low rows the titles move up with the bar; every other cell there
         * is placed from the right. */
        if (height == 24 && c[ViewConstraints_left_mode / 4] == ViewEdgeMode_Parent &&
            c[ViewConstraints_top_mode / 4] == ViewEdgeMode_Parent)
            put(cell, ViewConstraints_top_offset, bar_radius ? 0 : 2);
        if (is_a(cell, SelectedRowTextView_vtable))
            shape_title(cell);
        if (height == PICTURE && is_a(cell, MenuRowBitmapView_vtable))
            shape_picture(cell);
        if (height != 24 && is_line(cell))
            shape_line(cell, height);
    }
}

/* The frame around the scrolled part shows in the gap above and below. Apple's
 * frames have no background. */
static void shape_frame(void *frame, void *scrolled)
{
    uint32_t *flags = &RV_FIELD(frame, View_flags, uint32_t);
    int shaped = WORD(scrolled, ViewConstraints_top_offset) == END_GAP;
    inset(scrolled, ViewConstraints_top_offset, END_GAP, bar_radius ? END_GAP : 0);
    inset(scrolled, ViewConstraints_bottom_offset, END_GAP, bar_radius ? END_GAP : 0);
    if (bar_radius) {
        RV_FIELD(frame, View_background_color, uint32_t) =
            RV_FIELD(scrolled, View_background_color, uint32_t);
        *flags |= RV_FIELD(scrolled, View_flags, uint32_t) & ViewFlags_BackgroundStyle;
    } else if (shaped) {
        *flags &= ~(uint32_t)ViewFlags_BackgroundStyle;
    }
}

static void shape_list(void *list)
{
    static const uint16_t rows[] = {ListView_row_view, ListView_selected_row_view};
    for (unsigned i = 0; i < RV_COUNT(rows); i++) {
        void *row = RV_FIELD(list, rows[i], void *);
        if (!is_a(row, ListChildView_vtable) || !children(row) ||
            !is_view(child(row, 0)))
            continue;
        void *holder = child(row, 0);
        inset(row, ViewConstraints_left_offset, SIDE_GAP, bar_radius ? SIDE_GAP : 0);
        inset(row, ViewConstraints_right_offset, SIDE_GAP, bar_radius ? SIDE_GAP : 0);
        inset(holder, ViewConstraints_left_offset, 3, text_inset);
        inset(holder, ViewConstraints_right_offset, 3, text_inset);
        for (unsigned k = 0; k < children(holder); k++)
            if (is_view(child(holder, k)))
                shape_box(child(holder, k));
    }
    void *scrolled = RV_FIELD(list, View_parent, void *);
    void *frame = is_view(scrolled) ? RV_FIELD(scrolled, View_parent, void *) : NULL;
    if (is_view(frame))
        shape_frame(frame, scrolled);
}

static void shape_lists(void *view, int depth)
{
    if (!is_view(view) || !depth)
        return;
    if (is_a(view, ListView_vtable)) {
        shape_list(view);
        return;
    }
    for (unsigned i = 0; i < children(view); i++)
        shape_lists(child(view, i), depth - 1);
}

static uint32_t shape_new_screen(uint32_t manager, uint32_t screen, void *view,
                                 uint32_t instance, const void *next, uint32_t type,
                                 uint32_t own_views)
{
    uint32_t result =
        rv_hook_next(next, manager, screen, (uint32_t)view, instance, type, own_views);
    /* The last of the three resources that lay out a screen. */
    if (type == Resource_VCvs)
        shape_lists(view, DEPTH);
    return result;
}

/* Drawing */

static void copy(void *to, void *from, int source_top, const int32_t *source,
                 const int32_t *target, int top, int left, int bottom, int right,
                 unsigned alpha)
{
    if (!alpha || bottom <= top || right <= left)
        return;
    int32_t s[] = {source[0] + source_top, source[1] + left,
                   source[0] + source_top + bottom - top, source[1] + right},
            t[] = {target[0] + top, target[1] + left, target[0] + bottom,
                   target[1] + right};
    GraphicsContext_CopyRect(to, from, s, t, alpha, NULL);
}

/* `weight` of 256 parts `a`, the rest `b`. */
static uint32_t mix(uint32_t a, uint32_t b, uint32_t weight)
{
    uint32_t rest = 256 - weight;
    uint32_t rb = ((a & 0xff00ff) * weight + (b & 0xff00ff) * rest) >> 8;
    uint32_t ag = ((a >> 8) & 0xff00ff) * weight + ((b >> 8) & 0xff00ff) * rest;
    return (rb & 0xff00ff) | (ag & 0xff00ff00);
}

/* The corner pixels of a bar's curve, worked out once per radius. The bar's first
 * and last row are its light and dark line. They follow the corners: a pixel takes
 * the line's colour as far as the pixel outside it is uncovered. */
struct bar_curve {
    int radius;
    uint8_t width[RVT_SELECTION_RADIUS_MAX]; /* corner pixels in each row */

    struct {
        uint8_t under, line; /* parts of 255 of the bar, then of the line over it */
    } at[RVT_SELECTION_RADIUS_MAX][RVT_SELECTION_RADIUS_MAX];
};

/* The coverage of a picture's corner, worked out once per radius. */
struct picture_curve {
    int radius;
    uint8_t at[RVT_ARTWORK_RADIUS_MAX][RVT_ARTWORK_RADIUS_MAX];
};

enum { GLASS_BAR_ROWS = 53 }; /* the tallest row */

enum { STRIP = 5, STRIPS = PICTURE / STRIP, STRIP_SMALL = PICTURE_SMALL / STRIPS };

/* What the hooks below keep while they are bound. */
static struct rounded {
    uint32_t strip[STRIP * PICTURE]; /* STRIP rows of a picture */
    struct bar_curve bar;
    struct picture_curve picture;

    /* The bar as glass: the pixels at its ends and the colour between them, by row. */
    struct glass_bar_rows {
        struct glass_selection bar;
        uint32_t end[GLASS_BAR_ROWS][RVT_SELECTION_RADIUS_MAX], middle[GLASS_BAR_ROWS];
    } glass;

    /* Where the visible rows were drawn last. */
    struct drawn {
        void *list;
        int32_t row, rect[4];
    } drawn[16];
} *rounded;

static void set_bar_curve(int r)
{
    if (rounded->bar.radius == r)
        return;
    rounded->bar.radius = r;
    for (int y = 0; y < r; y++) {
        int x = 0;
        for (; x < r && corner_coverage(x, y ? y - 1 : 0, r) < 255; x++) {
            int outside = y ? (int)corner_coverage(x, y - 1, r) : 0;
            int line = (int)corner_coverage(x, y, r) - outside;
            rounded->bar.at[y][x].line = (uint8_t)line;
            rounded->bar.at[y][x].under =
                (uint8_t)(outside ? 255 * outside / (255 - line) : 0);
        }
        rounded->bar.width[y] = (uint8_t)x;
    }
}

/* What copy_bar draws from and to. */
struct bar {
    void *to, *from;
    const int32_t *source, *target;
    const uint8_t *picture; /* at the source's corner; NULL: only by Apple's copy */
    uint8_t *screen;        /* at the target's corner */
    uint32_t picture_stride, screen_stride;
    int top, left, bottom, right; /* of the clip, from the target's corner */
};

static const uint8_t *pixels_of(const void *context, uint32_t *stride)
{
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    *stride = RV_FIELD(bitmap, Bitmap_stride, uint32_t);
    return RV_FIELD(bitmap, Bitmap_format, uint16_t) == BMapFormat_BGRA8888
               ? RV_FIELD(bitmap, Bitmap_pixels, const uint8_t *)
               : NULL;
}

static void find_pixels(struct bar *b)
{
    const uint8_t *picture = pixels_of(b->from, &b->picture_stride);
    const uint8_t *screen = pixels_of(b->to, &b->screen_stride);
    if (!picture || !screen)
        return;
    int y = b->target[0] + RV_FIELD(b->to, GraphicsContext_origin_y, int32_t);
    int x = b->target[1] + RV_FIELD(b->to, GraphicsContext_origin_x, int32_t);
    b->top = RV_FIELD(b->to, GraphicsContext_clip_top, int32_t) - y;
    b->left = RV_FIELD(b->to, GraphicsContext_clip_left, int32_t) - x;
    b->bottom = RV_FIELD(b->to, GraphicsContext_clip_bottom, int32_t) - y;
    b->right = RV_FIELD(b->to, GraphicsContext_clip_right, int32_t) - x;
    b->screen = (uint8_t *)screen + y * (int32_t)b->screen_stride + x * 4;
    b->picture =
        picture +
        (b->source[0] + RV_FIELD(b->from, GraphicsContext_origin_y, int32_t)) *
            (int32_t)b->picture_stride +
        (b->source[1] + RV_FIELD(b->from, GraphicsContext_origin_x, int32_t)) * 4;
}

/* One pixel of the bar. Apple's copy sets up a rectangle for each call, so an
 * opaque pixel on an opaque one is mixed here, with the result of its Pixel_Mix:
 * there a channel above 127 counts one more. */
static void bar_pixel(const struct bar *b, int from_row, int row, int x, unsigned alpha)
{
    if (!alpha)
        return;
    if (b->picture) {
        if (row < b->top || row >= b->bottom || x < b->left || x >= b->right)
            return;
        uint32_t color = ((const uint32_t *)(b->picture + (uint32_t)from_row *
                                                              b->picture_stride))[x];
        uint32_t *out = (uint32_t *)(b->screen + row * (int32_t)b->screen_stride) + x;
        if (color >> 24 == 255 && *out >> 24 == 255) {
            uint32_t weight = alpha + (alpha >> 7), result = 0xff;
            for (int shift = 16; shift >= 0; shift -= 8) {
                uint32_t s = color >> shift & 0xff, d = *out >> shift & 0xff;
                uint32_t sum =
                    ((s + (s >> 7)) * weight + (d + (d >> 7)) * (256 - weight)) >> 8;
                result = result << 8 | (sum - (sum > 127));
            }
            *out = result;
            return;
        }
    }
    copy(b->to, b->from, from_row, b->source, b->target, row, x, row + 1, x + 1, alpha);
}

/* The bar as glass. Without the pixels at hand Apple's copy draws it. */
static int glass_bar(const struct bar *b, int width, int height, int radius)
{
    struct glass_bar_rows *g = &rounded->glass;
    if (!glass_is_bar || !b->picture || height > GLASS_BAR_ROWS || width < 2 * radius)
        return 0;
    if (g->bar.height != height || g->bar.radius != radius || g->bar.width != width) {
        g->bar.width = width;
        g->bar.height = height;
        g->bar.radius = radius;
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < radius; x++)
                g->end[y][x] = glass_selection_color(&g->bar, x, y);
            g->middle[y] = glass_selection_color(&g->bar, width / 2, y);
        }
    }
    int first = b->left > 0 ? b->left : 0, last = b->right < width ? b->right : width;
    for (int y = b->top > 0 ? b->top : 0; y < height && y < b->bottom; y++) {
        uint32_t *out = (uint32_t *)(b->screen + y * (int32_t)b->screen_stride);
        uint32_t middle = g->middle[y];
        for (int x = first; x < last; x++)
            out[x] = x < radius            ? g->end[y][x]
                     : x >= width - radius ? g->end[y][width - 1 - x]
                                           : middle;
    }
    return 1;
}

/* The bar from its cached picture. A row a pixel higher than the others leaves
 * that pixel empty below the bar. */
static uint32_t copy_bar(void *to, void *from, const int32_t *source,
                         const int32_t *target, const void *next, uint32_t alpha,
                         uint32_t mask)
{
    if (!in_rounded_list)
        return rv_hook_next(next, (uint32_t)to, (uint32_t)from, (uint32_t)source,
                            (uint32_t)target, alpha, mask);
    int height = target[2] - target[0], width = target[3] - target[1], spare = 0;
    for (unsigned i = 0; i < RV_COUNT(row_heights); i++)
        spare |= height == row_heights[i][1] + 1;
    int bar = height - spare, tall = bar > row_heights[0][0], half = bar / 2;
    int r = tall && bar_radius > TALL_RADIUS_MAX ? TALL_RADIUS_MAX : bar_radius;
    r = r > half ? half : r;
    r = r > width / 2 ? width / 2 : r;
    struct bar b = {.to = to, .from = from, .source = source, .target = target};
    find_pixels(&b);
    if (glass_bar(&b, width, bar, r))
        return 0;
    copy(to, from, r, source, target, r, 0, half, width, 255);
    copy(to, from, half + spare, source, target, half, 0, bar - r, width, 255);
    set_bar_curve(r);
    for (int y = 0; y < r; y++) {
        int in = rounded->bar.width[y];
        for (int low = 0; low < 2; low++) {
            int row = low ? bar - 1 - y : y;
            int from_row = low ? row + spare : row, line_row = low ? height - 1 : 0;
            copy(to, from, from_row, source, target, row, in, row + 1, width - in, 255);
            for (int x = 0; x < in; x++)
                for (int side = 0; side < 2; side++) {
                    int at = side ? width - 1 - x : x;
                    bar_pixel(&b, from_row, row, at, rounded->bar.at[y][x].under);
                    bar_pixel(&b, line_row, row, at, rounded->bar.at[y][x].line);
                }
        }
    }
    return 0;
}

/* What an icon with clear parts shows: the row behind it, which has one colour
 * across. `x` is the column to take it from and `y` the strip's first row. */
static void fill_strip(const uint8_t *pixels, uint32_t stride, int x, int y,
                       const int32_t *clip)
{
    uint32_t *out = rounded->strip;
    for (int row = 0; row < STRIP; row++) {
        int from = y + (row < STRIP_SMALL ? row : STRIP_SMALL - 1);
        from = from < clip[0] ? clip[0] : from >= clip[2] ? clip[2] - 1 : from;
        uint32_t color = ((const uint32_t *)(pixels + (uint32_t)from * stride))[x];
        for (int i = 0; i < PICTURE; i++)
            *out++ = color;
    }
}

static void set_picture_curve(int r)
{
    if (rounded->picture.radius == r)
        return;
    rounded->picture.radius = r;
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++)
            rounded->picture.at[y][x] = (uint8_t)corner_coverage(x, y, r);
}

/* Rounds a row's ends over what is on the screen. */
static void round_ends(uint32_t *row, const uint32_t *screen, const uint8_t *covered,
                       int first, int end)
{
    for (int i = 0; i < rounded->picture.radius && covered[i] < 255; i++) {
        int ends[] = {i, PICTURE_SMALL - 1 - i};
        for (unsigned k = 0; k < RV_COUNT(ends); k++)
            if (ends[k] >= first && ends[k] < end)
                row[ends[k]] =
                    mix(row[ends[k]], screen[ends[k]], covered[i]) | 0xff000000;
    }
}

/* One strip of the picture inside `clip`: its five rows become four, and each
 * pixel lies between two of the picture's. (left, top) is the picture's corner
 * and `first` the strip's first row in it. */
static void draw_strip(uint8_t *pixels, uint32_t stride, const int32_t *clip, int left,
                       int top, int first)
{
    enum { SIDE = PICTURE_SMALL };

    int begin = clip[1] > left ? clip[1] - left : 0;
    int end = clip[3] < left + SIDE ? clip[3] - left : SIDE;

    if (begin >= end)
        return;
    set_picture_curve(picture_radius);
    for (int k = 0; k < STRIP_SMALL; k++) {
        int y = first + k;
        if (top + y < clip[0] || top + y >= clip[2])
            continue;
        const uint32_t *above = rounded->strip + k * PICTURE;
        uint32_t *out = (uint32_t *)(pixels + (uint32_t)(top + y) * stride) + left;
        uint32_t row[SIDE];
        picture_row(row, above, above + PICTURE, (unsigned)k);
        int edge = y < SIDE / 2 ? y : SIDE - 1 - y;
        if (edge < picture_radius)
            round_ends(row, out, rounded->picture.at[edge], begin, end);
        memcpy(out + begin, row + begin, (uint32_t)(end - begin) * sizeof *row);
    }
}

/* A tall row's picture with round corners. The firmware's own copy brings five of
 * its rows at a time to the list's 32 bits, whatever its format. */
static uint32_t copy_picture(void *to, void *from, const int32_t *source,
                             const int32_t *target, const void *next, uint32_t alpha,
                             uint32_t mask)
{
    uint32_t bitmap[Bitmap_bytes / 4], context[GraphicsContext_bytes / 4];
    const uint8_t *picture = RV_FIELD(from, GraphicsContext_bitmap, const uint8_t *);
    const uint8_t *screen = RV_FIELD(to, GraphicsContext_bitmap, const uint8_t *);
    const int32_t *size = (const int32_t *)(picture + Bitmap_bounds);
    const int32_t *clip = &RV_FIELD(to, GraphicsContext_clip_top, int32_t);
    if (!in_rounded_list || size[2] - size[0] != PICTURE ||
        size[3] - size[1] != PICTURE ||
        RV_FIELD(screen, Bitmap_format, uint16_t) != BMapFormat_BGRA8888 ||
        !RV_FIELD(screen, Bitmap_pixels, void *) ||
        !RV_FIELD(picture, Bitmap_pixels, void *))
        return rv_hook_next(next, (uint32_t)to, (uint32_t)from, (uint32_t)source,
                            (uint32_t)target, alpha, mask);
    const int32_t whole[] = {0, 0, STRIP, PICTURE};
    memcpy(bitmap, screen, sizeof bitmap);
    memcpy(context, to, sizeof context);
    RV_FIELD(bitmap, Bitmap_pixels, void *) = rounded->strip;
    RV_FIELD(bitmap, Bitmap_stride, uint32_t) = PICTURE * 4;
    memcpy((uint8_t *)bitmap + Bitmap_bounds, whole, sizeof whole);
    RV_FIELD(context, GraphicsContext_bitmap, void *) = bitmap;
    RV_FIELD(context, GraphicsContext_origin_x, int32_t) = 0;
    RV_FIELD(context, GraphicsContext_origin_y, int32_t) = 0;
    memcpy((uint8_t *)context + GraphicsContext_clip_top, whole, sizeof whole);

    int left = target[1] + RV_FIELD(to, GraphicsContext_origin_x, int32_t);
    int top = target[0] + RV_FIELD(to, GraphicsContext_origin_y, int32_t);
    uint32_t stride = RV_FIELD(screen, Bitmap_stride, uint32_t);
    uint8_t *pixels = RV_FIELD(screen, Bitmap_pixels, uint8_t *);
    int opaque = RV_FIELD(picture, Bitmap_format, uint16_t) == BMapFormat_RGB565;
    for (int i = 0; i < STRIPS; i++) {
        int first = i * STRIP_SMALL;
        if (top + first >= clip[2] || top + first + STRIP_SMALL <= clip[0])
            continue;
        if (!opaque)
            fill_strip(pixels, stride, left + PICTURE_SMALL / 2, top + first, clip);
        const int32_t part[] = {i * STRIP, 0, (i + 1) * STRIP, PICTURE};
        GraphicsContext_CopyRect(context, from, part, whole, 255, NULL);
        draw_strip(pixels, stride, clip, left, top, first);
    }
    return 0;
}

/* The scroll bar's top, middle and bottom from the middle columns of Apple's
 * pictures. */
static uint32_t copy_scroll_bar(uint32_t cache, uint32_t to, const int32_t *source,
                                const int32_t *target, const void *next, uint32_t alpha)
{
    int32_t s[] = {source[0], source[1] + SCROLL_BAR_FIRST, source[2],
                   source[1] + SCROLL_BAR_FIRST + SCROLL_BAR_WIDTH},
            t[] = {target[0], target[3] - 1 - SCROLL_BAR_WIDTH, target[2],
                   target[3] - 1};
    return rv_hook_next(next, cache, to, (uint32_t)s, (uint32_t)t, alpha, 0);
}

/* The lines of the plain rows. A row's line is its last pixel row, so the bar
 * hides its own. The row before the bar is drawn without one. */
static void show_lines(void *list, int shown)
{
    void *row = RV_FIELD(list, ListView_row_view, void *);
    void *holder = children(row) ? child(row, 0) : NULL;
    for (unsigned i = 0; is_view(holder) && i < children(holder); i++) {
        void *box = child(holder, i);
        for (unsigned k = 0; is_view(box) && k < children(box); k++) {
            void *cell = child(box, k);
            if (!is_view(cell) || !is_line(cell))
                continue;
            uint32_t *flags = &RV_FIELD(cell, View_flags, uint32_t);
            *flags &= ~(uint32_t)ViewFlags_BackgroundStyle;
            if (shown)
                *flags |= ViewFlags_BackgroundStyle;
        }
    }
}

/* Whether a list has these rows, and whether they are tall enough for lines. */
static int is_rounded(void *list, int *tall)
{
    void *row = RV_FIELD(list, ListView_row_view, void *);
    if (!is_a(row, ListChildView_vtable))
        return 0;
    const int32_t *bounds = &RV_FIELD(row, View_bounds, int32_t);
    *tall = bounds[2] - bounds[0] > row_heights[0][0] + 1;
    return WORD(row, ViewConstraints_left_offset) == SIDE_GAP;
}

static int highlighted_row(void *list)
{
    void *row = RV_FIELD(list, ListView_row_view, void *);
    return RV_FIELD(row, ListChildView_has_selection, uint8_t)
               ? RV_FIELD(row, ListChildView_selected_row, int32_t)
               : -1;
}

static uint32_t draw_row(void *list, uint32_t argument, uint32_t clip, int32_t row,
                         const void *next, const int32_t *rect, uint32_t highlighted)
{
    int tall = 0, was = in_rounded_list;
    in_rounded_list = is_rounded(list, &tall);
    int hide = in_rounded_list && tall && highlighted_row(list) == row + 1;
    if (in_rounded_list && tall) {
        struct drawn *d = &rounded->drawn[(uint32_t)row % RV_COUNT(rounded->drawn)];
        d->list = list;
        d->row = row;
        memcpy(d->rect, rect, sizeof d->rect);
    }
    if (hide)
        show_lines(list, 0);
    uint32_t result = rv_hook_next(next, (uint32_t)list, argument, clip, (uint32_t)row,
                                   (uint32_t)rect, highlighted);
    if (hide)
        show_lines(list, 1);
    in_rounded_list = was;
    return result;
}

/* The line above the bar belongs to the row before it, so it is drawn again
 * with the row. */
static uint32_t invalidate_row(void *list, int32_t row, const void *next)
{
    int tall = 0;
    uint32_t result = rv_hook_next(next, (uint32_t)list, (uint32_t)row, 0, 0, 0, 0);
    if (row <= 0 || !is_rounded(list, &tall) || !tall)
        return result;
    const struct drawn *d = &rounded->drawn[(uint32_t)row % RV_COUNT(rounded->drawn)];
    if (d->list == list && d->row == row) {
        int32_t line[] = {d->rect[0] - 1, d->rect[1], d->rect[0], d->rect[3]};
        View_InvalidateRect(list, line);
    } else {
        rv_hook_next(next, (uint32_t)list, (uint32_t)row - 1, 0, 0, 0, 0);
    }
    return result;
}

static const struct rv_hook row_hooks[] = {
    /* After the filter in render.c that tints pictures: copy_picture draws them. */
    RV_HOOK_FILTER_AT(RV_SITE_MenuRowBitmapView_Blit_call, copy_picture, 1),
    RV_HOOK_FILTER(RV_SITE_UI_ApplyInstanceResources_entry, shape_new_screen),
    RV_HOOK_FILTER(RV_SITE_View_DrawBackgroundAndBorder_CopySelection_call, copy_bar),
    RV_HOOK_FILTER(RV_SITE_ListView_DrawRow_slot, draw_row),
    RV_HOOK_FILTER(RV_SITE_ListView_InvalidateRow_slot, invalidate_row),
    RV_HOOK_FILTER(RV_SITE_MPScrollBarView_DrawImages_Top_call, copy_scroll_bar),
    RV_HOOK_FILTER(RV_SITE_MPScrollBarView_DrawImages_Center_call, copy_scroll_bar),
    RV_HOOK_FILTER(RV_SITE_MPScrollBarView_DrawImages_Bottom_call, copy_scroll_bar),
};
static int rows_hooked;

/* All of them, or none. */
static int bind(int wanted)
{
    if (wanted == rows_hooked)
        return 1;
    unsigned done = rows_hooked ? RV_COUNT(row_hooks) : 0;
    if (wanted) {
        rounded = rv_alloc(self, sizeof *rounded);
        if (!rounded)
            return 0;
        memset(rounded, 0, sizeof *rounded);
    }
    while (wanted && done < RV_COUNT(row_hooks) &&
           rv_hook_bind(self, &row_hooks[done]) == RV_OK)
        done++;
    rows_hooked = wanted && done == RV_COUNT(row_hooks);
    while (!rows_hooked && done)
        rv_hook_unbind(self, &row_hooks[--done]);
    if (!rows_hooked) {
        rv_free(self, rounded);
        rounded = NULL;
    }
    return rows_hooked == wanted;
}

void list_rows_set(int choice)
{
    bar_choice = choice;
}

static int wanted_radius(void)
{
    switch (bar_choice) {
    case BAR_THEME:
        return style_selection_radius();
    case BAR_ROUNDED:
        return ROUNDED_BAR_RADIUS;
    case BAR_PILL:
        return PILL_BAR_RADIUS;
    default:
        return 0;
    }
}

/* The curve of a picture inside the bar's, a few pixels further in. */
static int follow_radius(int radius)
{
    int tall = radius > TALL_RADIUS_MAX ? TALL_RADIUS_MAX : radius;
    int inside = tall - PICTURE_INSET, least = radius < 4 ? radius : 4;
    return inside > least ? inside : least;
}

static void shape(int radius, int pictures)
{
    if (radius == bar_radius && pictures == picture_radius)
        return;
    /* Square while another theme holds the shape. */
    if (!bind(radius != 0) || look_bar_set((uint8_t)radius, SIDE_GAP) != RV_OK) {
        bind(0);
        radius = pictures = 0;
    }
    bar_radius = radius;
    picture_radius = pictures;
    /* Not rv_ui_selection_shape: an interface's bar may show on the pages. */
    text_inset = rv_ui_selection_padding((uint8_t)radius);
    if (rounded)
        memset(rounded->drawn, 0, sizeof rounded->drawn);
    shape_lists(UI_GetRootView(), 2 * DEPTH);
    rv_ui_redraw(self);
}

/* Takes the bar's look from the theme. The next draw makes its pixels. */
static void follow_glass(void)
{
    const uint8_t *pane = glass_pane(RVT_GLASS_SELECTION_BAR);
    glass_is_bar = pane && rounded;
    if (!glass_is_bar)
        return;
    struct glass_selection *bar = &rounded->glass.bar;
    memcpy(&bar->look, pane, sizeof bar->look);
    if (pane[RVT_GLASS_FLAGS] & RVT_GLASS_FLAG_ACCENT)
        memcpy(bar->look.tint, style_color(RVT_ROLE_ACCENT_FILL),
               sizeof bar->look.tint);
    memcpy(bar->under, style_color(RVT_ROLE_BACKGROUND), sizeof bar->under);
    bar->height = 0;
}

void list_rows_follow(void)
{
    int radius = wanted_radius(), pictures = follow_radius(radius);
    if (bar_choice == BAR_THEME && style_artwork_radius() >= 0)
        pictures = style_artwork_radius();
    shape(radius, pictures);
    follow_glass();
}

void list_rows_restore(void)
{
    glass_is_bar = 0;
    shape(0, 0);
}
