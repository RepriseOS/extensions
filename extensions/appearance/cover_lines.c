/* SPDX-License-Identifier: GPL-3.0-only */

/* The slanted edges of a round cover in Now Playing. The cover stands still there, and
 * CoverFlowEdges_SmoothCenter blends both edges along two fixed lines, over the whole
 * width of a square cover. With round corners the edge leaves these lines. The curve is
 * already blended where it is steep. Where it is flat it runs along the steps of the
 * edge. There the cover's part of a pixel follows from the line and the curve together. */

#include "cover_lines.h"
#include "../shared/cover_curve.h"

enum {
    ROW = 320,
    PIXEL = 1 << 16, /* all lengths are 16.16 */
    LEFT = 9,        /* the columns of the cover */
    COLUMNS = 137,
    /* Both lines of CoverFlowEdges_SmoothCenter with the half pixel it adds, in the
     * first column, and their steps. */
    UPPER = 32 * PIXEL + PIXEL * 8 / 10,
    UPPER_STEP = PIXEL * 104 / 1360,
    LOWER = 168 * PIXEL + PIXEL * 69 / 100,
    LOWER_STEP = -PIXEL * 573 / 13600,
    /* The curve on the screen lies this far above and below the one in `drops`. It also
     * lies half a column further out, see `drop_at`. All three values are measured. */
    UPPER_OUT = PIXEL * 11 / 10,
    UPPER_EASE = 256 * 10 / 44, /* 1 / (4 * UPPER_OUT), of 256 */
    LOWER_OUT = PIXEL * 65 / 100,
    LOWER_EASE = 256 * 100 / 260,
    FLAT = 2 * PIXEL, /* a curve that lies lower is blended already */
    PARTS = 32,       /* parts of a pixel */
    POINT_SHIFT = 8,
    SIDE = COVER_CURVE_SIDE << POINT_SHIFT,
};

static const uint32_t CHANNELS = 0x07e0f81f; /* green above red and blue */

/* Where a column's middle lies on the cover, from its left or right side: at
 * `from` * (`near` + `from` * `bend`) >> 12 of SIDE, with `from` twice the distance on
 * the screen. The left side is nearer to the viewer, 17 to 15. This follows the turn
 * exactly at the sides. In the middle, where the curve is flat, it is off by up to 0.35
 * pixels. */
static const struct {
    int32_t near, bend;
} turned[2] = {{432212, 186}, {555172, -270}};

/* How many rows the curve lies below the edge in a column, before it is moved out. */
static inline int32_t drop_at(const uint16_t *drops, int side, int from, int32_t height)
{
    int32_t point = from * (turned[side].near + from * turned[side].bend) >> 12;
    point += SIDE / COLUMNS / 2;
    if (point >= SIDE / 2)
        return 0;
    const uint16_t *at = &drops[point >> POINT_SHIFT];
    int32_t part = (at[0] - at[1]) * (point & ((1 << POINT_SHIFT) - 1)) >> POINT_SHIFT;
    return (at[0] - part) * (height >> 12) >> 4;
}

/* The same moved out. It meets the edge without a bend. */
static int32_t moved_out(int32_t drop, int32_t out, int32_t ease)
{
    if (drop >= 2 * out)
        return drop - out;
    return ((drop >> 8) * (drop >> 8) >> 4) * ease >> 4;
}

/* 16.16 rows in parts of a pixel. */
static inline int part_of(int32_t rows)
{
    return rows <= 0 ? 0 : rows >= PIXEL ? PARTS : (rows + PIXEL / PARTS / 2) >> 11;
}

static inline uint32_t spread(uint32_t pixel)
{
    return (pixel | pixel << 16) & CHANNELS;
}

/* A sum of spread pixels times their parts, PARTS in all. */
static inline uint16_t blended(uint32_t sum)
{
    sum = sum / PARTS & CHANNELS;
    return (uint16_t)(sum | sum >> 16);
}

/* `curved` is 0 on the straight part, where each pixel shows one thing alone. */
static inline void smooth_upper(uint16_t *column, int32_t line, int32_t drop,
                                int curved)
{
    uint16_t *pixel = column + (line >> 16) * ROW;
    uint16_t behind = pixel[-ROW];
    int32_t edge = line + drop;
    for (int row = line >> 16; row < edge >> 16; row++, pixel += ROW)
        *pixel = behind;
    /* The curve can have taken a part of this pixel. The one below shows the cover, less
     * a small part where the curve is steep. */
    uint32_t cover = spread(curved ? pixel[ROW] : *pixel);
    uint32_t above = (uint32_t)part_of(edge & (PIXEL - 1));
    *pixel = blended(spread(behind) * above + cover * (PARTS - above));
}

/* The cover ends at the line and the reflection starts there. With a drop both leave the
 * line. What is behind them shows in between. */
static inline void smooth_lower(uint16_t *column, int32_t line, int32_t drop,
                                int curved, uint16_t behind)
{
    int32_t end = line - drop, start = line + drop;
    int row = end >> 16, last = start >> 16;
    uint16_t *pixel = column + row * ROW;
    if (!curved) {
        uint32_t part = (uint32_t)part_of(line & (PIXEL - 1));
        int is_cover = (line & (PIXEL - 1)) >= PIXEL / 2;
        *pixel = blended(spread(pixel[is_cover ? 0 : -ROW]) * part +
                         spread(pixel[is_cover ? ROW : 0]) * (PARTS - part));
        return;
    }
    uint32_t cover = spread(pixel[-ROW]);
    uint32_t reflection = spread(pixel[(last + 1 - row) * ROW]);
    for (; row <= last; row++, pixel += ROW) {
        int upper = part_of(end - row * PIXEL),
            lower = part_of((row + 1) * PIXEL - start);
        int open = PARTS - upper - lower;
        if (open < 0) /* both were rounded up */
            open = 0, lower = PARTS - upper;
        *pixel = blended(cover * (uint32_t)upper + reflection * (uint32_t)lower +
                         spread(behind) * (uint32_t)open);
    }
}

void cover_lines_smooth(uint16_t *pixels, const uint16_t *drops)
{
    for (int side = 0; side < 2; side++) {
        int step = side ? -1 : 1;
        int column = side ? COLUMNS - 1 : 0;
        int outside = LEFT + column - step;
        /* What is behind the cover, seen last on the way to its middle. */
        uint16_t behind = pixels[(LOWER + column * LOWER_STEP) / PIXEL * ROW + outside];
        int32_t drop = 1; /* 0 from the end of the curve to the middle */
        for (int from = 1; from <= COLUMNS - side; from += 2, column += step) {
            int32_t upper = UPPER + column * UPPER_STEP;
            int32_t lower = LOWER + column * LOWER_STEP;
            if (drop)
                drop = drop_at(drops, side, from, lower - upper);
            uint16_t *at = pixels + LEFT + column;
            int32_t down = moved_out(drop, UPPER_OUT, UPPER_EASE);
            int32_t up = moved_out(drop, LOWER_OUT, LOWER_EASE);
            if (down < FLAT)
                smooth_upper(at, upper, down, drop != 0);
            if (up < FLAT)
                smooth_lower(at, lower, up, drop != 0, behind);
            else
                behind = at[(lower >> 16) * ROW];
        }
    }
}
