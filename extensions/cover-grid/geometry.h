/* SPDX-License-Identifier: GPL-3.0-only */

/* The grid's layout inside the canvas, shared with the host tests: four
 * columns of covers with gaps and margins, two full rows above the caption
 * strip and a third peeking in, the lifted selected cover, the scrollbar and
 * the card an album opens as. */

#ifndef COVER_GRID_GEOMETRY_H
#define COVER_GRID_GEOMETRY_H
#include <stdint.h>

enum {
    GRID_COLUMNS = 4,
    GRID_COVER = 77,
    GRID_GAP = 2,
    GRID_MARGIN = 3,
    GRID_PITCH = GRID_COVER + GRID_GAP,
    /* The selected cover grows by this much on each side, inside a
     * selection-coloured edge and a shadow. */
    GRID_LIFT = 5,
    GRID_LIFT_SIZE = GRID_COVER + 2 * GRID_LIFT,
    GRID_EDGE = 2,
    GRID_SHADOW = 3,
    /* The caption strip at the bottom: the visible rows of the Now Playing
     * status bar's background. */
    GRID_CAPTION = 22,
    /* Rows that fit entirely above the caption strip; a third peeks below. */
    GRID_FULL_ROWS = 2,
    GRID_VISIBLE_ROWS = GRID_FULL_ROWS + 1,
    GRID_VISIBLE_COVERS = GRID_COLUMNS * GRID_VISIBLE_ROWS,
    /* Rows above the visible ones whose covers are kept loaded: two scrolls up. */
    GRID_ROWS_ABOVE = 2 * GRID_FULL_ROWS,
    /* Albums the artwork session loads before its centre, as measured. */
    GRID_SESSION_BEHIND = 3,

    /* Cover Flow's track list: its header picture and rows. */
    CARD_WIDTH = 256,
    CARD_HEADER = 43,
    CARD_ROW = 24,
    CARD_ROWS = 7,
    CARD_HEIGHT = CARD_HEADER + CARD_ROWS * CARD_ROW,

    /* The opening runs from 0 to CARD_DONE, the closing back. The cover grows
     * into the card and fades to the finished track list. */
    CARD_DONE = 256,
    CARD_GROWN = 176,
    CARD_FADE_FROM = 104,
    CARD_WEIGHT = 32, /* full weight of the art's fade */
    CARD_DIM = 128,   /* how much of 256 the grid around the card loses */
};

struct card_box {
    int x, y, width, height;
};

static inline int grid_clamp(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

/* The first visible row after moving the selection to `index`: the selection
 * stays within the two full rows. Down scrolls by one row, as the third row
 * shows what follows. Up puts the selection in the lower full row, so the row
 * above it shows too and the row it left peeks in at the bottom. */
static inline int grid_top_row(int top, int index)
{
    int row = index / GRID_COLUMNS;
    if (row < top)
        return row < GRID_FULL_ROWS ? 0 : row - GRID_FULL_ROWS + 1;
    if (row >= top + GRID_FULL_ROWS)
        return row - GRID_FULL_ROWS + 1;
    return top;
}

/* The album the artwork session is centred on at rest. It loads from
 * GRID_SESSION_BEHIND albums before the centre on, so it starts
 * GRID_ROWS_ABOVE rows above the visible ones and reaches far past them. */
static inline int grid_center(int top)
{
    int row = top - GRID_ROWS_ABOVE;
    return (row < 0 ? 0 : row) * GRID_COLUMNS + GRID_SESSION_BEHIND;
}

/* The top left of album `index`'s cell with `top` the first visible row; 0
 * when the cell is not among the visible rows. */
static inline int grid_cell(int index, int top, int *x, int *y)
{
    int row = index / GRID_COLUMNS - top;
    if (index < 0 || row < 0 || row >= GRID_VISIBLE_ROWS)
        return 0;
    *x = GRID_MARGIN + index % GRID_COLUMNS * GRID_PITCH;
    *y = GRID_MARGIN + row * GRID_PITCH;
    return 1;
}

/* The lifted cover's origin for the cover at (x, y): centred on it and shifted
 * inward so that its edge stays inside `width` and above the caption strip,
 * `height` being the covers' area. */
static inline void grid_lift_origin(int x, int y, int width, int height, int *lx,
                                    int *ly)
{
    *lx = grid_clamp(x - GRID_LIFT, GRID_EDGE, width - GRID_LIFT_SIZE - GRID_EDGE);
    *ly = grid_clamp(y - GRID_LIFT, GRID_EDGE, height - GRID_LIFT_SIZE - GRID_EDGE);
}

/* The stock list thumb: a track from 1 px below the top to 2 px above the
 * bottom of the covers' area, a thumb as long as the visible fraction (at
 * least `minimum`) placed by the scrolled fraction, with its art reaching 1 px
 * above and 2 px below it. 0 when the grid does not scroll. */
static inline int grid_scrollbar_span(int count, int top, int height, int minimum,
                                      int *y0, int *y1)
{
    int rows = (count + GRID_COLUMNS - 1) / GRID_COLUMNS;
    if (rows <= GRID_FULL_ROWS)
        return 0;
    int track = height - 3;
    int scroll = (rows - GRID_FULL_ROWS) * GRID_PITCH;
    int length = track * height / (scroll + height);
    if (length < minimum)
        length = minimum;
    if (length > track)
        length = track;
    int position = (track - length) * top * GRID_PITCH / scroll;
    *y0 = position;
    *y1 = position + length + 3;
    return 1;
}

/* The part of 256 of the growing that is done at `progress`: it speeds up and
 * slows down evenly, so a closing that starts halfway continues from the same
 * box. */
static inline int card_grown(int progress)
{
    int p = progress >= CARD_GROWN ? 256 : progress * 256 / CARD_GROWN;
    return p * p * (768 - 2 * p) >> 16;
}

/* The card at `progress`, between the lifted cover at (x, y) and its place in
 * the middle of the canvas, down to the bottom of the screen as Cover Flow's
 * track list is. */
static inline struct card_box card_box(int progress, int x, int y, int width,
                                       int height)
{
    int eased = card_grown(progress);
    int left = (width - CARD_WIDTH) / 2, top = height - CARD_HEIGHT;
    int right = left + CARD_WIDTH, bottom = top + CARD_HEIGHT;
    /* Each edge moves on its own, so none ever steps back. */
    struct card_box box = {x + (left - x) * eased / 256, y + (top - y) * eased / 256, 0,
                           0};
    x += GRID_LIFT_SIZE;
    y += GRID_LIFT_SIZE;
    box.width = x + (right - x) * eased / 256 - box.x;
    box.height = y + (bottom - y) * eased / 256 - box.y;
    return box;
}

/* The box around two boxes: a frame of the movement redraws where the card was
 * and where it is, since from a corner cell an edge moves inward. */
static inline struct card_box card_union(struct card_box a, struct card_box b)
{
    int right = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    int bottom = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    struct card_box box = {a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, 0, 0};
    box.width = right - box.x;
    box.height = bottom - box.y;
    return box;
}

/* How far the art has faded to the track list, up to CARD_WEIGHT. */
static inline int card_fade(int progress)
{
    return grid_clamp((progress - CARD_FADE_FROM) * CARD_WEIGHT /
                          (CARD_DONE - CARD_FADE_FROM),
                      0, CARD_WEIGHT);
}

/* The first visible track after moving the selection to `index`. */
static inline int card_first_row(int first, int index)
{
    if (index < first)
        return index;
    return index >= first + CARD_ROWS ? index - CARD_ROWS + 1 : first;
}

/* The scrollbar thumb beside the tracks, from the first row's top; 0 when
 * every track fits. */
static inline int card_scrollbar_span(int count, int first, int minimum, int *y0,
                                      int *y1)
{
    if (count <= CARD_ROWS)
        return 0;
    int track = CARD_ROWS * CARD_ROW - 2;
    int length = track * CARD_ROWS / count;
    if (length < minimum)
        length = minimum;
    *y0 = 1 + (track - length) * first / (count - CARD_ROWS);
    *y1 = *y0 + length;
    return 1;
}

#endif
