/* SPDX-License-Identifier: GPL-3.0-only */

#pragma GCC optimize("O2")

/* Blends the edges of the covers in Cover Flow, once all of them are drawn. The pixel
 * at an edge gets the colour of the cover and of what lies beyond, by the part of it on
 * either side: at the slanted upper and lower edges in each column, at the upright sides
 * in each row. */

#include "cover_edges.h"

enum {
    DEPTH_FAR = 32767,
    WHOLE = 32, /* parts of a pixel */
    DEPTH_SHIFT = 12,
    DEPTH_SLACK = 32, /* rounding in the depths of a cover */
    PIXEL = 1 << 16,
    CLOSE = 128, /* depths of a column between two covers that cross */
    HIDDEN = 8,  /* columns to pass over at once */
};

static const uint32_t CHANNELS = 0x07e0f81f; /* green above red and blue */

static inline int32_t scaled(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 16);
}

static inline int32_t size(int32_t value)
{
    return value < 0 ? -value : value;
}

/* The firmware draws from corners on eighths of a pixel. */
static inline int32_t on_eighths(int32_t value)
{
    return (value + 0x1000) & ~0x1fff;
}

static inline uint32_t spread(uint32_t pixel)
{
    return (pixel | pixel << 16) & CHANNELS;
}

static inline uint16_t blend(uint32_t pixel, uint32_t other, uint32_t part)
{
    uint32_t from = spread(pixel);
    uint32_t mixed = (from + (((spread(other) - from) * part) / WHOLE)) & CHANNELS;
    return (uint16_t)(mixed | mixed >> 16);
}

static inline uint16_t *raw_depth(const struct edge_surface *from, int x, int y)
{
    return &from->depth[from->width * (y & ~7) + 8 * ((x & ~7) + (y & 7)) + (x & 7)];
}

static inline int32_t depth_at(const struct edge_surface *from, int x, int y)
{
    return from->tiles ? from->tiles->depth(x, y) : *raw_depth(from, x, y);
}

/* As `compare` in cover_ground.h. */
static struct depth_rows compare_rows(const struct edge_surface *from, int x, int y,
                                      int32_t least, int32_t most)
{
    if (from->tiles)
        return from->tiles->compare(x, y, least, most);
    struct depth_rows out = {0, 0};
    const uint16_t *depth = raw_depth(from, x, y & ~7);
    for (int row = 0; row < 8; row++, depth += 8) {
        out.nearer |= (unsigned)(*depth < least) << row;
        out.further |= (unsigned)(*depth > most) << row;
    }
    return out;
}

/* An edge from column `x` to `end`. y is 16.16 and the depth has DEPTH_SHIFT more
 * bits, both with their step to the next column. */
struct edge {
    int x, end;
    int32_t y, y_step, depth, depth_step;
};

/* Whether a nearer cover hides the edge in this column and HIDDEN - 1 further on.
 * It most often hides the columns between them too. */
static inline int hidden_on(const struct edge_surface *to, const struct edge *at,
                            int32_t slack)
{
    int x = at->x + HIDDEN - 1, row = (at->y + (HIDDEN - 1) * at->y_step) >> 16;
    int32_t own = (at->depth + (HIDDEN - 1) * at->depth_step) >> DEPTH_SHIFT;
    return x < at->end && row >= 0 && row < to->height &&
           depth_at(to, x, row) < own - slack;
}

static inline void next(struct edge *at, int columns)
{
    at->x += columns;
    at->y += columns * at->y_step;
    at->depth += columns * at->depth_step;
}

static inline int32_t slack_of(const struct edge *at)
{
    return (size(at->depth_step) >> (DEPTH_SHIFT - 1)) + DEPTH_SLACK;
}

enum { NUMBER_BITS = 5, NUMBER = (1 << NUMBER_BITS) - 1, DEPTH_STEP_SHIFT = 4 };

static void mark_nearest(const struct edge *at, int number, uint16_t *nearest)
{
    int32_t depth = at->depth;
    for (int x = at->x; x < at->end; x++, depth += at->depth_step) {
        int32_t mark =
            (depth >> (DEPTH_SHIFT + DEPTH_STEP_SHIFT) << NUMBER_BITS) | number;
        if (mark < nearest[x])
            nearest[x] = (uint16_t)mark;
    }
}

/* Leaves out the columns at both ends whose edge pixel has no row above or below. */
static void clip_rows(const struct edge_surface *to, struct edge *at)
{
    int32_t most = (to->height - 1) * PIXEL;
    while (at->x < at->end && (at->y < PIXEL || at->y >= most))
        next(at, 1);
    int32_t last = at->y + (at->end - 1 - at->x) * at->y_step;
    for (; at->x < at->end && (last < PIXEL || last >= most); last -= at->y_step)
        at->end--;
}

/* Whether pixel (x, y) shows the cover with this depth. */
static inline int shows(const struct edge_surface *to, int x, int y, int32_t own,
                        int32_t slack)
{
    return size(depth_at(to, x, y) - own) <= slack;
}

enum { MOST_MISSING = 2 };

/* The firmware starts the upper edge of some covers one row low, and a single column
 * two. Fills the rows from `row` on with the colour below them. Returns 0 where the
 * cover does not start within MOST_MISSING rows. */
static int fill_missing(const struct edge_surface *to, int x, int row, int32_t own,
                        int32_t slack)
{
    int missing = 0;
    while (!shows(to, x, row + missing, own, slack))
        if (++missing > MOST_MISSING || row + missing >= to->height ||
            depth_at(to, x, row + missing - 1) < own)
            return 0;
    uint16_t *pixel = to->color + to->width * row + x;
    for (int i = 0; i < missing; i++, pixel += to->width) {
        *pixel = to->color[to->width * (row + missing) + x];
        if (to->tiles)
            to->tiles->set_depth(x, row + i, (uint16_t)own);
        else
            *raw_depth(to, x, row + i) = (uint16_t)own;
    }
    return 1;
}

/* Where two covers cross, the nearest has the column. */
static inline int is_nearest(const struct edge_surface *to, int x, int32_t own,
                             int32_t slack, int number)
{
    unsigned mark = to->nearest[x];
    return (mark & NUMBER) == (unsigned)number ||
           own - (int32_t)(mark >> NUMBER_BITS << DEPTH_STEP_SHIFT) > slack + CLOSE;
}

static inline int part_of(int32_t rows)
{
    return rows <= 0 ? 0 : rows >= PIXEL ? WHOLE : (int)(rows >> 11);
}

/* How far apart two colours are. */
static inline int32_t difference(uint32_t a, uint32_t b)
{
    return size((int32_t)(a >> 11) - (int32_t)(b >> 11)) +
           size((int32_t)(a >> 6 & 31) - (int32_t)(b >> 6 & 31)) +
           size((int32_t)(a & 31) - (int32_t)(b & 31));
}

/* The pixel on the lower edge, `above` of it on the cover. The reflection starts there
 * and has the depths of the cover. The firmware draws the cover where more than half
 * of the pixel is above the edge, `drawn` of WHOLE, and the reflection elsewhere. The
 * pixel keeps its own colour for the one that drew it: the last row of a picture can be
 * a line that no other row has. Close to half either can have drawn it: the reflection
 * where the colour is like the one below, else the cover. On an edge that turns level
 * such a pixel gets the colours of its neighbours. */
static inline uint16_t lower_pixel(const uint16_t *pixel, int width, uint32_t above,
                                   uint32_t drawn, int is_level)
{
    enum { MOST_REFLECTED = WHOLE / 2 - 4, LEAST_COVERED = WHOLE / 2 + 4, ALIKE = 12 };

    if (drawn >= LEAST_COVERED)
        return blend(pixel[width], *pixel, above);
    if (drawn <= MOST_REFLECTED)
        return blend(*pixel, pixel[-width], above);
    uint32_t own = *pixel, cover = pixel[-width], reflection = pixel[width];
    if (is_level)
        return blend(reflection, cover, above);
    int32_t unlike = difference(own, reflection);
    if (unlike > ALIKE || unlike > difference(own, cover))
        return blend(reflection, own, above);
    return blend(own, cover, above);
}

/* The pixel on the edge shows the cover or what is behind. The other of the two is
 * next to it. `drawn` is where the firmware has the edge, which `level` can move. */
static inline __attribute__((always_inline)) void
smooth_edge(const struct edge_surface *to, struct edge at, struct edge drawn,
            int number, int is_upper, int fills)
{
    int32_t moved = drawn.y + (at.x - drawn.x) * drawn.y_step - at.y;
    int32_t moved_step = drawn.y_step - at.y_step, first = at.x;
    int is_level = moved || moved_step;
    int32_t slack = slack_of(&at);
    const int width = to->width;
    uint16_t *const color = to->color;
    int row = -1;
    uint16_t *pixels = color;
    for (; at.x < at.end; next(&at, 1)) {
        if (at.y >> 16 != row) {
            row = at.y >> 16;
            pixels = color + width * row;
        }
        int32_t own = at.depth >> DEPTH_SHIFT;
        int32_t here = depth_at(to, at.x, row) - own;
        if (here < -slack) {
            if (hidden_on(to, &at, slack))
                next(&at, HIDDEN - 1);
            continue;
        }
        if (!is_nearest(to, at.x, own, slack, number))
            continue;
        uint32_t above = (uint32_t)at.y << 16 >> 27; /* of WHOLE */
        uint16_t *pixel = pixels + at.x;
        if (here <= slack) {
            if (!is_upper) {
                uint32_t part = above;
                if (is_level) /* it can be in the next row */
                    part = (uint32_t)part_of(at.y + moved +
                                             (at.x - first) * moved_step - row * PIXEL);
                *pixel = lower_pixel(pixel, width, above, part, is_level);
            } else if (above && depth_at(to, at.x, row - 1) >= own - slack)
                *pixel = blend(*pixel, pixel[-width], above);
        } else if (is_upper &&
                   (shows(to, at.x, row + 1, own, slack) ||
                    (fills && fill_missing(to, at.x, row + 1, own, slack)))) {
            *pixel = blend(*pixel, pixel[width], WHOLE - above);
        }
    }
}

/* A level edge lies between two rows. One that turns level moves there over its
 * last pixel of height. A cover comes to rest with both edges in the middle of a row,
 * and the firmware leaves out both rows. `up` is what rounds to the row below. */
static void level(int32_t y[2], int32_t up)
{
    int32_t high = size(y[1] - y[0]);
    if (high >= PIXEL)
        return;
    int32_t row = ((y[0] + y[1]) / 2 + up) & -PIXEL;
    y[0] = row + scaled(y[0] - row, high);
    y[1] = row + scaled(y[1] - row, high);
}

enum {
    TURNED = 64,        /* sixteenths of a unit between the depths of the sides */
    FURTHEST = 1 << 25, /* 512 units */
};

/* A cover on the screen, its left side first. The depth is of the first column. */
struct shape {
    struct edge columns;
    int32_t start, wide; /* from the left side to the middle of the first column */
    int32_t upper[2], lower[2];
    int32_t away[2]; /* the distances of the sides */
    int turned;      /* 0 where the cover faces the viewer, up to TURNED */
};

/* Whether the cover has columns on the screen. */
static int place(const struct edge_surface *to, const struct edge_view *view,
                 const struct edge_cover *cover, struct shape *out)
{
    int32_t x[2], depth[2];
    int flip = 0;
    for (int i = 0; i < 2; i++) {
        int32_t away = view->away - cover->z[i];
        /* The firmware cuts off the part nearer than depth 0. Such a cover stays as drawn. */
        if (away <= view->depth_scale * (PIXEL / DEPTH_FAR))
            return 0;
        uint32_t inverse = 0x80000000u / ((uint32_t)away >> 8); /* 1 / away << 39 */
        int32_t across = (int32_t)(((int64_t)cover->x[i] * inverse) >> 23);
        int32_t up = (int32_t)(((int64_t)cover->upper[i] * inverse) >> 23);
        int32_t down = (int32_t)(((int64_t)cover->lower[i] * inverse) >> 23);
        x[i] = on_eighths(to->width * (PIXEL / 2) + across * view->scale_x);
        out->upper[i] = on_eighths(to->height * (PIXEL / 2) + up * view->scale_y);
        out->lower[i] = on_eighths(to->height * (PIXEL / 2) + down * view->scale_y);
        depth[i] = DEPTH_FAR - (int32_t)(((int64_t)view->depth_scale * inverse) >> 23);
        out->away[i] = (away < FURTHEST ? away : FURTHEST) >> 10;
    }
    if (x[0] > x[1]) {
        flip = 1;
        int32_t upper = out->upper[0], lower = out->lower[0];
        out->upper[0] = out->upper[1];
        out->lower[0] = out->lower[1];
        out->upper[1] = upper;
        out->lower[1] = lower;
        int32_t away = out->away[0];
        out->away[0] = out->away[1];
        out->away[1] = away;
    }
    int32_t apart = size(cover->z[0] - cover->z[1]) >> 12;
    out->turned = apart < TURNED ? apart : TURNED;
    int32_t left = x[flip];
    struct edge *at = &out->columns;
    out->wide = x[!flip] - left;
    at->x = (left + PIXEL / 2 - 1) >> 16;
    at->end = (x[!flip] + PIXEL / 2 - 1) >> 16;
    if (at->x < 0)
        at->x = 0;
    if (at->end > to->width)
        at->end = to->width;
    if (at->x >= at->end || out->wide < PIXEL)
        return 0;
    out->start = at->x * PIXEL + PIXEL / 2 - left;
    at->depth_step = (depth[!flip] - depth[flip]) * PIXEL / (out->wide >> 12);
    at->depth = (depth[flip] << DEPTH_SHIFT) + scaled(at->depth_step, out->start);
    return 1;
}

static struct edge edge_of(const struct shape *shape, const int32_t y[2])
{
    struct edge at = shape->columns;
    at.y_step = (y[1] - y[0]) * 16 / (shape->wide >> 12);
    at.y = y[0] + scaled(at.y_step, shape->start);
    return at;
}

/* A point on the side of a cover, in POINT parts of a step of its curve. */
enum { POINT_SHIFT = 5, POINT = 1 << POINT_SHIFT, SIDE = EDGE_CURVE_SIDE * POINT };

/* Appearance draws the curve of a turned cover this many rows outside, and half a
 * column. */
enum { OUT_ROWS = PIXEL * 6 / 10 };

/* The curve of a cover: its drops, and how far outside it is. */
struct curve {
    const uint16_t *drops;
    int points;
    int32_t rows, eased; /* 1 / (4 * rows) */
};

/* The first column whose middle is at `point` or right of it. */
static int column_of(const struct shape *shape, int point)
{
    int32_t right = point * shape->away[1];
    int32_t all = right + (SIDE - point) * shape->away[0];
    int32_t x = scaled(right / (all >> 14) << 2, shape->wide) - shape->start;
    return shape->columns.x + (x < 0 ? 0 : (x + PIXEL - 1) >> 16);
}

/* The point in the middle of a column. */
static int point_of(const struct shape *shape, int column)
{
    int32_t x = shape->start + (column - shape->columns.x) * PIXEL;
    int32_t part = x / (shape->wide >> 14); /* of 1 << 14 */
    int32_t left = part * shape->away[0];
    int32_t all = left + ((1 << 14) - part) * shape->away[1];
    return left / (all / SIDE);
}

/* How many rows the curve lies below the upper edge of a cover `height` high. */
static int32_t drop_at(const struct curve *curve, int point, int32_t height)
{
    point = (point > SIDE / 2 ? SIDE - point : point) + curve->points;
    if (point >= SIDE / 2)
        return 0;
    const uint16_t *drops = &curve->drops[point > 0 ? point >> POINT_SHIFT : 0];
    int32_t part = (drops[0] - drops[1]) * (point & (POINT - 1)) >> POINT_SHIFT;
    return scaled(drops[0] - part, height);
}

/* The same as drawn. It meets the edge without a bend. */
static int32_t drawn_drop(const struct curve *curve, int32_t drop)
{
    if (drop < 2 * curve->rows)
        return scaled(scaled(drop, drop), curve->eased);
    return drop - curve->rows;
}

/* Appearance has blended the curve. Where it is flat it runs along the edge, and only
 * both together tell how much of a pixel the cover has. These are the points where the
 * curve lies less than FLAT_ROWS from the edge and, past the first row, drops by less
 * than a pixel from one column to the next. */
struct flat {
    int from, end; /* from the side to the middle */
};

static struct flat flat_part(const struct shape *shape, const struct curve *curve,
                             int32_t height)
{
    enum { FLAT_ROWS = 2 };

    int32_t across = shape->wide / EDGE_CURVE_SIDE, last = 0;
    struct flat flat = {SIDE / 2, SIDE / 2};
    while (flat.from > 0) {
        int32_t whole = drop_at(curve, flat.from - POINT, height);
        int32_t drop = drawn_drop(curve, whole);
        if (drop >= FLAT_ROWS * PIXEL || (drop >= PIXEL && drop - last > across))
            break;
        if (!whole) /* the curve can start within the step before */
            flat.end = flat.from;
        flat.from -= POINT;
        last = drop;
    }
    return flat;
}

/* The upper edge of a column with the curve, at `y`. */
static void smooth_top(const struct edge_surface *to, int x, int32_t y, int32_t own,
                       int32_t slack)
{
    int row = y >> 16;
    if (row < 2 || row + 1 + MOST_MISSING >= to->height ||
        depth_at(to, x, row) < own - slack || !fill_missing(to, x, row + 1, own, slack))
        return;
    uint16_t *pixel = to->color + to->width * row + x;
    if (shows(to, x, row - 1, own, slack))
        pixel[-to->width] = pixel[-2 * to->width];
    *pixel = blend(pixel[to->width], pixel[-to->width], part_of(y & (PIXEL - 1)));
}

/* What lies behind the cover next to it, seen last between it and its reflection. */
struct behind {
    uint32_t color;
    int seen;
};

/* The lower edge of a column with the curve. The cover ends at `y`, and the reflection
 * starts at `end`. A pixel between them can show both, and what is behind. */
static void smooth_bottom(const struct edge_surface *to, int x, int32_t y, int32_t end,
                          int32_t own, int32_t slack, struct behind *behind)
{
    int row = y >> 16, last = end >> 16;
    if (row < 1 || last + 1 >= to->height || !shows(to, x, row - 1, own, slack) ||
        !shows(to, x, last + 1, own, slack))
        return;
    uint16_t *pixel = to->color + to->width * row + x;
    uint32_t cover = spread(pixel[-to->width]);
    uint32_t reflection = spread(pixel[(last + 1 - row) * to->width]);
    int middle = (y / 2 + end / 2) >> 16;
    if (middle * PIXEL >= y && (middle + 1) * PIXEL <= end &&
        !shows(to, x, middle, own, slack)) {
        behind->color = spread(pixel[(middle - row) * to->width]);
        behind->seen = 1;
    }
    for (; row <= last; row++, pixel += to->width) {
        int32_t depth = depth_at(to, x, row);
        if (depth < own - slack)
            continue;
        uint32_t upper = (uint32_t)part_of(y - row * PIXEL);
        uint32_t lower = (uint32_t)part_of((row + 1) * PIXEL - end);
        uint32_t rest = WHOLE - upper - lower;
        if (rest == WHOLE && depth > own + slack)
            continue; /* it shows what is behind */
        uint32_t other = behind->seen ? behind->color : reflection;
        uint32_t mixed =
            (cover * upper + reflection * lower + other * rest) / WHOLE & CHANNELS;
        *pixel = (uint16_t)(mixed | mixed >> 16);
    }
}

static inline int within(int value, int least, int most)
{
    return value < least ? least : value > most ? most : value;
}

/* A side of a cover, or of its reflection. */
struct side {
    int32_t x;
    int inwards; /* 1 on the left, -1 on the right */
    int32_t depth, slack;
    int32_t near; /* the width of the cover at the scale of this side */
};

/* The pixels at the side in rows `from` to `end`, `x` with the curve. A pixel with the
 * cover next to it shows the cover where at least half of it is covered. */
static void smooth_side_rows(const struct edge_surface *to, const struct side *side,
                             int32_t x, int from, int end, int round)
{
    int column = x >> 16, in = side->inwards, width = to->width;
    int32_t part = part_of(x & (PIXEL - 1)); /* left of the side */
    int32_t least = side->depth - side->slack, most = side->depth + side->slack;
    if (in < 0)
        part = WHOLE - part;
    for (int row = from; row < end; row = (row | 7) + 1) {
        int top = row & ~7;
        struct depth_rows inner = compare_rows(to, column + in, row, least, most);
        unsigned rows = 0xffu << (row - top) & ~(inner.nearer | inner.further);
        if (end - top < 8)
            rows &= (1u << (end - top)) - 1;
        rows &= 0xff;
        if (!rows)
            continue;
        struct depth_rows here = compare_rows(to, column, row, least, most);
        rows &= ~(here.nearer | compare_rows(to, column - in, row, least, most).nearer);
        uint16_t *pixel = to->color + width * top + column;
        for (; rows; rows >>= 1, here.further >>= 1, pixel += width) {
            if (!(rows & 1))
                continue;
            uint32_t cover = pixel[in], beyond = pixel[-in];
            if (!round && !(here.further & 1))
                cover = *pixel;
            else if (!round)
                beyond = *pixel;
            *pixel = blend(cover, beyond, (uint32_t)part);
        }
    }
}

/* The rows `from` to `end`. The curve starts at `start` and runs down, or up where
 * `down` is -1, until the side is straight. Rows where it is a pixel or more inside are
 * blended already. */
static void smooth_side_part(const struct edge_surface *to, const struct side *side,
                             const struct curve *curve, int32_t height, int32_t start,
                             int down, int from, int end)
{
    from = from < 0 ? 0 : from;
    end = end > to->height ? to->height : end;
    int32_t step =
        curve ? SIDE * PIXEL / (height >> 8) : 0; /* 1/256 of a point to a row */
    while (curve && from < end) {
        int row = down > 0 ? from : end - 1;
        int32_t along = (row * PIXEL + PIXEL / 2 - start) * down;
        int point = within(scaled(along, step) >> 8, 0, SIDE / 2);
        int32_t drop = drop_at(curve, point, side->near) - curve->rows;
        if (drop <= 0)
            break;
        if (drop < PIXEL)
            smooth_side_rows(to, side, side->x + drop * side->inwards, row, row + 1, 1);
        if (down > 0)
            from++;
        else
            end--;
    }
    smooth_side_rows(to, side, side->x, from, end, curve != 0);
}

/* The upright side of a cover and of its reflection, which is half as high. At rest
 * the sides of the middle cover lie between two columns and stay as drawn. */
static void smooth_side(const struct edge_surface *to, const struct shape *shape,
                        const uint16_t *drops, int number, int right)
{
    const struct edge *columns = &shape->columns;
    struct side side = {.inwards = right ? -1 : 1};
    side.x = columns->x * PIXEL + PIXEL / 2 - shape->start + (right ? shape->wide : 0);
    int inner = (side.x >> 16) + side.inwards;
    if (!(side.x & (PIXEL - 1)) || side.x < 2 * PIXEL ||
        side.x >= (to->width - 2) * PIXEL || shape->wide < 4 * PIXEL)
        return;
    side.depth =
        (columns->depth + (inner - columns->x) * columns->depth_step) >> DEPTH_SHIFT;
    side.slack = slack_of(columns) + (size(columns->depth_step) >> DEPTH_SHIFT);
    if (!is_nearest(to, inner, side.depth, side.slack, number))
        return;
    int32_t upper = shape->upper[right], lower = shape->lower[right];
    int32_t height = lower - upper;
    if (height < 16 * PIXEL)
        return;
    side.near =
        scaled(shape->wide, (shape->away[!right] << 10) / (shape->away[right] >> 6));
    struct curve curve, *round = 0;
    if (drops) {
        curve = (struct curve){
            .drops = drops,
            .points = scaled(SIDE * PIXEL / (height >> 16),
                             OUT_ROWS / TURNED * shape->turned) >>
                      16,
            .rows = PIXEL / 2 / TURNED * shape->turned,
        };
        round = &curve;
    }
    int first = (upper + PIXEL - 1) >> 16, middle = (upper + height / 2) >> 16;
    int last = lower >> 16, below = (lower + PIXEL - 1) >> 16;
    smooth_side_part(to, &side, round, height, upper, 1, first, middle);
    smooth_side_part(to, &side, round, height, lower, -1, middle, last);
    smooth_side_part(to, &side, round, height, lower, 1, below, below + (height >> 17));
}

/* The columns `from` to `end` of a corner, the outermost first. */
static void smooth_curve(const struct edge_surface *to, const struct shape *shape,
                         const struct curve *curve, struct edge upper,
                         struct edge lower, int number, int from, int end, int step)
{
    struct behind behind = {0, 0};
    int32_t slack = slack_of(&upper);
    int x = step > 0 ? from : end - 1;
    next(&upper, x - upper.x);
    next(&lower, x - lower.x);
    /* The curve is steep there, so that the column before the first is open. */
    int before = x - step, row = lower.y >> 16;
    if (before >= 0 && before < to->width && row >= 0 && row < to->height &&
        depth_at(to, before, row) > (upper.depth >> DEPTH_SHIFT) + slack) {
        behind.color = spread(to->color[to->width * row + before]);
        behind.seen = 1;
    }
    for (int left = end - from; left > 0;
         left--, next(&upper, step), next(&lower, step)) {
        int32_t own = upper.depth >> DEPTH_SHIFT;
        if (!is_nearest(to, upper.x, own, slack, number))
            continue;
        int32_t drop = drawn_drop(
            curve, drop_at(curve, point_of(shape, upper.x), lower.y - upper.y));
        smooth_top(to, upper.x, upper.y + drop, own, slack);
        smooth_bottom(to, upper.x, lower.y - drop, lower.y + drop, own, slack, &behind);
    }
}

static struct edge between(const struct edge_surface *to, struct edge at, int from,
                           int end)
{
    next(&at, from - at.x);
    at.end = end;
    clip_rows(to, &at);
    return at;
}

/* Where a level lower edge lies in the middle of a row, the firmware draws that row in
 * some columns only while the cover still turns a little. The edge then lies above the
 * row, as it does before. Other covers with level edges stay as drawn. */
static void smooth_cover(const struct edge_surface *to, struct shape *shape,
                         const uint16_t *drops, int number, int fills)
{
    if (fills) { /* else the corners are not known */
        smooth_side(to, shape, drops, number, 0);
        smooth_side(to, shape, drops, number, 1);
    }
    int upper_slants = shape->upper[0] != shape->upper[1];
    int lower_moves = shape->lower[0] != shape->lower[1] ||
                      (shape->lower[0] & (PIXEL - 1)) == PIXEL / 2;
    if (!upper_slants && !lower_moves)
        return;
    struct edge drawn = edge_of(shape, shape->lower);
    level(shape->lower, 0);
    level(shape->upper, PIXEL / 2);
    struct edge upper = edge_of(shape, shape->upper),
                lower = edge_of(shape, shape->lower);
    int first = upper.x, last = upper.end, from = first, end = last;
    if (drops) {
        struct curve curve = {
            .drops = drops,
            .points = SIDE / TURNED * shape->turned / 2 / (shape->wide >> 16),
            .rows = OUT_ROWS / TURNED * shape->turned,
        };
        if (curve.rows)
            curve.eased = (int32_t)(0x40000000u / (uint32_t)curve.rows);
        struct flat left = flat_part(shape, &curve, shape->lower[0] - shape->upper[0]);
        struct flat right = flat_part(shape, &curve, shape->lower[1] - shape->upper[1]);
        from = within(column_of(shape, left.end), first, last);
        end = within(column_of(shape, SIDE - right.end), from, last);
        smooth_curve(to, shape, &curve, upper, lower, number,
                     within(column_of(shape, left.from), first, from), from, 1);
        smooth_curve(to, shape, &curve, upper, lower, number, end,
                     within(column_of(shape, SIDE - right.from), end, last), -1);
    }
    if (upper_slants)
        smooth_edge(to, between(to, upper, from, end), upper, number, 1, fills);
    if (lower_moves)
        smooth_edge(to, between(to, lower, from, end), drawn, number, 0, 0);
}

void cover_edges_smooth(const struct edge_surface *to, const struct edge_view *view,
                        const struct edge_cover *covers, int count, int fills)
{
    struct shape shape;
    if (to->width > EDGE_WIDTH)
        return;
    for (int x = 0; x < to->width; x++)
        to->nearest[x] = 0xffff;
    for (int i = 0; i < count; i++)
        if (place(to, view, &covers[i], &shape))
            mark_nearest(&shape.columns, i, to->nearest);
    for (int i = 0; i < count; i++)
        if (place(to, view, &covers[i], &shape))
            smooth_cover(to, &shape, covers[i].drops, i, fills);
}
