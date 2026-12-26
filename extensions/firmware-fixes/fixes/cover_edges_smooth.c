/* SPDX-License-Identifier: GPL-3.0-only */

#pragma GCC optimize("O2")

/* Blends the slanted upper and lower edges of the covers in Cover Flow, once all
 * of them are drawn. In each column the pixel at the edge gets the colour of the
 * cover and of what lies beyond, by the part of it on either side. */

#include "cover_edges.h"

enum {
    DEPTH_FAR = 32767,
    WHOLE = 32, /* parts of a pixel */
    DEPTH_SHIFT = 12,
    DEPTH_SLACK = 32, /* rounding in the depths of a cover */
    PIXEL = 1 << 16,
    CLOSE = 128, /* depths of a column between two covers that cross */
    MOST_WIDTH = 320,
    HIDDEN = 8, /* columns to pass over at once */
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

static inline uint16_t *depth_of(const struct edge_surface *from, int x, int y)
{
    return &from->depth[from->width * (y & ~7) + 8 * ((x & ~7) + (y & 7)) + (x & 7)];
}

static inline int32_t depth_at(const struct edge_surface *from, int x, int y)
{
    return *depth_of(from, x, y);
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

/* The nearest cover of each column: its depth in steps of 16 above its number. Where
 * two covers cross, the pixels fit the depths of both. Only the nearest blends them. */
static uint16_t nearest[MOST_WIDTH];

enum { NUMBER_BITS = 5, NUMBER = (1 << NUMBER_BITS) - 1, DEPTH_STEP_SHIFT = 4 };

static void mark_nearest(const struct edge *at, int number)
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

enum { HIDDEN_HERE = -1, FURTHER_DOWN = 3 };

/* How many rows below its edge the cover starts in this column, up to 2. */
static int rows_missing(const struct edge_surface *to, const struct edge *at,
                        int32_t slack)
{
    int32_t own = at->depth >> DEPTH_SHIFT;
    int row = (at->y + PIXEL / 2 - 1) >> 16;
    if (at->x >= at->end || row + 2 >= to->height)
        return HIDDEN_HERE;
    for (int i = 0; i < 3; i++) {
        int32_t off = depth_at(to, at->x, row + i) - own;
        if (size(off) <= slack)
            return i;
        if (off < 0)
            return HIDDEN_HERE;
    }
    return FURTHER_DOWN;
}

/* The firmware starts the upper edge of some covers one row low, in nearly
 * all columns. On a round corner some columns start low too: there it takes more of
 * them than the curves have. */
static int starts_low(const struct edge_surface *to, struct edge at, int number)
{
    enum { ENOUGH_LOW = 3, ENOUGH_ROUND = 8, ENOUGH_RIGHT = 4, APART = 2 };

    int32_t slack = slack_of(&at);
    int low = 0, right = 0, round = 0;
    for (; at.x < at.end && right < ENOUGH_RIGHT; next(&at, APART)) {
        if ((nearest[at.x] & NUMBER) != number)
            continue;
        int missing = rows_missing(to, &at, slack);
        low += missing == 1;
        right += missing == 0;
        round |= missing == FURTHER_DOWN;
    }
    return right < ENOUGH_RIGHT && low > 2 * right &&
           low >= (round ? ENOUGH_ROUND : ENOUGH_LOW);
}

/* Draws the missing row of such a cover from the one below it. A single column
 * between two others can lack two. */
static void add_row(const struct edge_surface *to, struct edge at, int number)
{
    int32_t slack = slack_of(&at);
    int before = HIDDEN_HERE, missing = rows_missing(to, &at, slack);
    while (at.x < at.end) {
        struct edge now = at;
        next(&at, 1);
        int after = rows_missing(to, &at, slack);
        int alone = before < 2 && after < 2;
        if ((nearest[now.x] & NUMBER) == number &&
            (missing == 1 || (missing == 2 && alone))) {
            int row = (now.y + PIXEL / 2 - 1) >> 16;
            uint16_t *pixel = to->color + to->width * row + now.x;
            uint16_t color = pixel[missing * to->width];
            for (int i = 0; i < missing; i++, pixel += to->width) {
                *pixel = color;
                *depth_of(to, now.x, row + i) = (uint16_t)(now.depth >> DEPTH_SHIFT);
            }
        }
        before = missing;
        missing = after;
    }
}

/* The columns of a round corner at one end of the edge. `step` leads away from it.
 * A corner starts two rows low or more and ends where two columns in a row are not
 * low. A shallow edge can be one row low far beyond the curve, which has few such
 * columns. */
static int corner_columns(const struct edge_surface *to, struct edge at, int number,
                          int step)
{
    enum { SHALLOW = PIXEL / 32 }; /* per column */

    int32_t slack = slack_of(&at);
    int first = at.x, last = at.end, corner = 0, deep = 0, straight = 0;
    if (step < 0)
        next(&at, last - 1 - first);
    for (int i = 1; at.x >= first && at.x < last && straight < 2;
         i++, next(&at, step)) {
        if ((nearest[at.x] & NUMBER) != number)
            continue;
        int missing = rows_missing(to, &at, slack);
        if (!corner && missing < 2)
            return 0;
        straight = missing > 0 ? 0 : straight + 1;
        if (missing > 0)
            corner = i;
        if (missing > 1)
            deep = i;
    }
    int most = deep + deep / 3 + 1;
    if (corner > most && size(at.y_step) < SHALLOW)
        corner = most;
    return corner > 2 ? corner : 0; /* the side itself can start low */
}

/* Where a round corner ends the cover and its reflection both leave out a row that lies
 * between them. It gets the colour of the one it belongs to. */
static void close_gap(const struct edge_surface *to, struct edge at, int number)
{
    int32_t slack = slack_of(&at);
    for (; at.x < at.end; next(&at, 1)) {
        int32_t own = at.depth >> DEPTH_SHIFT;
        int edge = at.y >> 16;
        if ((nearest[at.x] & NUMBER) != number || edge < 2 || edge + 2 >= to->height)
            continue;
        for (int row = edge - 1; row <= edge + 1; row++) {
            if (depth_at(to, at.x, row) <= own + slack ||
                size(depth_at(to, at.x, row - 1) - own) > slack ||
                size(depth_at(to, at.x, row + 1) - own) > slack)
                continue;
            uint16_t *pixel = to->color + to->width * row + at.x;
            *pixel = pixel[row < edge ? -to->width : to->width];
            *depth_of(to, at.x, row) = (uint16_t)own;
            break;
        }
    }
}

/* The pixel on the edge shows the cover or what is behind. The other of the two is
 * next to it. The reflection starts at the lower edge and has the depths of the
 * cover: there the pixel gets the colours of its neighbours. */
static inline __attribute__((always_inline)) void
smooth_edge(const struct edge_surface *to, struct edge at, int number, int is_upper)
{
    int32_t slack = slack_of(&at);
    const int width = to->width;
    uint16_t *const color = to->color;
    const uint16_t *const depths = to->depth;
    int row = -1;
    uint16_t *pixels = color;
    const uint16_t *tiles = depths;
    for (; at.x < at.end; next(&at, 1)) {
        if (at.y >> 16 != row) {
            row = at.y >> 16;
            pixels = color + width * row;
            tiles = depths + width * (row & ~7) + 8 * (row & 7);
        }
        int32_t own = at.depth >> DEPTH_SHIFT;
        int32_t here = tiles[8 * at.x - 7 * (at.x & 7)] - own;
        if (here < -slack) {
            if (hidden_on(to, &at, slack))
                next(&at, HIDDEN - 1);
            continue;
        }
        unsigned mark = nearest[at.x];
        if ((mark & NUMBER) != (unsigned)number &&
            own - (int32_t)(mark >> NUMBER_BITS << DEPTH_STEP_SHIFT) <= slack + CLOSE)
            continue;
        uint32_t above = (uint32_t)at.y << 16 >> 27; /* of WHOLE */
        uint16_t *pixel = pixels + at.x;
        if (here <= slack) {
            if (!is_upper)
                *pixel = blend(pixel[width], pixel[-width], above);
            else if (above && depth_at(to, at.x, row - 1) >= own - slack)
                *pixel = blend(*pixel, pixel[-width], above);
        } else if (is_upper && size(depth_at(to, at.x, row + 1) - own) <= slack) {
            *pixel = blend(*pixel, pixel[width], WHOLE - above);
        }
    }
}

/* A level edge lies between two rows. One that turns level moves there over its
 * last pixel of height. */
static void level(int32_t *left, int32_t *right)
{
    int32_t high = size(*right - *left);
    if (high >= PIXEL)
        return;
    int32_t row = ((*left + *right) / 2 + PIXEL / 2) & -PIXEL;
    *left = row + scaled(*left - row, high);
    *right = row + scaled(*right - row, high);
}

/* A cover on the screen, its left side first. The depth is of the first column. */
struct shape {
    struct edge columns;
    int32_t start, wide; /* from the left side to the middle of the first column */
    int32_t upper[2], lower[2];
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
    }
    if (x[0] > x[1]) {
        flip = 1;
        int32_t upper = out->upper[0], lower = out->lower[0];
        out->upper[0] = out->upper[1];
        out->lower[0] = out->lower[1];
        out->upper[1] = upper;
        out->lower[1] = lower;
    }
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

static struct edge edge_of(const struct edge_surface *to, const struct shape *shape,
                           int32_t from, int32_t end)
{
    struct edge at = shape->columns;
    at.y_step = (end - from) * 16 / (shape->wide >> 12);
    at.y = from + scaled(at.y_step, shape->start);
    clip_rows(to, &at);
    return at;
}

/* Leaves out the round corners, whose pixels fit their curve. */
static void smooth_between(const struct edge_surface *to, struct edge at, int number,
                           int left, int right, int is_upper)
{
    int most = (at.end - at.x) * 3 / 8;
    /* A round cover has no straight part. */
    if (left > most || right > most)
        return;
    next(&at, left);
    at.end -= right;
    if (is_upper)
        smooth_edge(to, at, number, 1);
    else
        smooth_edge(to, at, number, 0);
}

/* The gaps lie where the curve is shallow: in the inner part of each corner and in the
 * columns next to it. */
static void close_gaps(const struct edge_surface *to, struct edge at, int number,
                       int left, int right)
{
    enum { BESIDE = 8 };

    int first = at.x, last = at.end;
    if (left) {
        struct edge part = at;
        next(&part, left / 3);
        if (first + left + BESIDE < last)
            part.end = first + left + BESIDE;
        close_gap(to, part, number);
    }
    if (right) {
        int from = last - right - BESIDE;
        at.end = last - right / 3;
        if (from > first)
            next(&at, from - first);
        close_gap(to, at, number);
    }
}

/* Blends an edge from `from` to `end` between its round corners. */
static void smooth_slanted(const struct edge_surface *to, const struct shape *shape,
                           const int32_t *ends, int number, int left, int right,
                           int is_upper)
{
    int32_t from = ends[0], end = ends[1];
    if (from == end)
        return;
    level(&from, &end);
    smooth_between(to, edge_of(to, shape, from, end), number, left, right, is_upper);
}

/* A cover with level edges has only the gaps next to its round corners. The pixels of
 * the corners and of a low row are where the edge is before `level` moves it. */
static void smooth_cover(const struct edge_surface *to, const struct shape *shape,
                         int number)
{
    const int32_t *upper = shape->upper, *lower = shape->lower;
    struct edge at = edge_of(to, shape, upper[0], upper[1]);
    if (upper[0] != upper[1] && starts_low(to, at, number))
        add_row(to, at, number);
    int left = corner_columns(to, at, number, 1);
    int right = corner_columns(to, at, number, -1);
    smooth_slanted(to, shape, upper, number, left, right, 1);
    if (left || right)
        close_gaps(to, edge_of(to, shape, lower[0], lower[1]), number, left, right);
    smooth_slanted(to, shape, lower, number, left, right, 0);
}

void cover_edges_smooth(const struct edge_surface *to, const struct edge_view *view,
                        const struct edge_cover *covers, int count)
{
    struct shape shape;
    if (to->width > MOST_WIDTH)
        return;
    for (int x = 0; x < to->width; x++)
        nearest[x] = 0xffff;
    for (int i = 0; i < count; i++)
        if (place(to, view, &covers[i], &shape))
            mark_nearest(&shape.columns, i);
    for (int i = 0; i < count; i++)
        if (place(to, view, &covers[i], &shape))
            smooth_cover(to, &shape, i);
}
