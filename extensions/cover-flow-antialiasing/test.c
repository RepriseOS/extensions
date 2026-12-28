/* SPDX-License-Identifier: GPL-3.0-only */

/* A black cover on white, drawn in steps as the firmware does. Its reflection is
 * white or grey and has the depths of the cover. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cover_edges.h"

enum { WIDTH = 320, HEIGHT = 240, GUARD = 1024, REFLECTION = 24, FAR = 65535 };

static uint16_t colors[WIDTH * HEIGHT + 2 * GUARD], depths[WIDTH * HEIGHT + 2 * GUARD];
static uint16_t before[WIDTH * HEIGHT];
static uint16_t *const color = colors + GUARD, *const depth = depths + GUARD;

/* The round corners of the cover, NULL for none. */
static const uint16_t *drops;
static int fills = 1;

/* The last row of the cover is a red line. */
static int lined;

/* The same cover this many times, all at one depth. Only one of them blends a pixel. */
static int same = 1;

static const struct edge_view view = {160, 160, 160 << 16, 906990};

/* The firmware draws from corners on eighths of a pixel. */
static double on_eighths(double value)
{
    return floor(value * 8 + 0.5) / 8;
}

struct drawn {
    double left, right, upper[2], lower[2], depth[2];
};

static double at(double from, double end, const struct drawn *cover, int x)
{
    return from + (end - from) * (x + 0.5 - cover->left) / (cover->right - cover->left);
}

static struct drawn project(const struct edge_cover *cover)
{
    struct drawn out;
    double x[2];
    for (int i = 0; i < 2; i++) {
        double away = 160 - cover->z[i] / 65536.0;
        x[i] = on_eighths(WIDTH / 2 + cover->x[i] / 65536.0 * 160 / away);
        out.upper[i] = on_eighths(HEIGHT / 2 + cover->upper[i] / 65536.0 * 160 / away);
        out.lower[i] = on_eighths(HEIGHT / 2 + cover->lower[i] / 65536.0 * 160 / away);
        out.depth[i] = 32767 - 906990 / away;
    }
    out.left = x[0];
    out.right = x[1];
    return out;
}

static uint16_t nearest[EDGE_WIDTH];

static void smooth(const struct edge_cover *cover)
{
    struct edge_cover with[2] = {*cover, *cover};
    with[0].drops = with[1].drops = drops;
    memcpy(before, color, sizeof before);
    const struct edge_surface to = {color, depth, WIDTH, HEIGHT, NULL, nearest};
    cover_edges_smooth(&to, &view, with, same, fills);
    for (int i = 0; i < GUARD; i++) {
        assert(colors[i] == 0xffff && color[WIDTH * HEIGHT + i] == 0xffff);
        assert(depths[i] == FAR && depth[WIDTH * HEIGHT + i] == FAR);
    }
}

/* `low` columns start one row low. */
static struct drawn draw(const struct edge_cover *cover, int low)
{
    struct drawn out = project(cover);
    memset(colors, 0xff, sizeof colors);
    memset(depths, 0xff, sizeof depths);
    for (int column = 0; column < WIDTH; column++) {
        if (column + 0.5 < out.left || column + 0.5 >= out.right)
            continue;
        double upper = at(out.upper[0], out.upper[1], &out, column);
        double lower = at(out.lower[0], out.lower[1], &out, column);
        if (column - out.left < low)
            upper += 1;
        for (int y = 0; y < HEIGHT; y++) {
            if (y + 0.5 < upper || y + 0.5 >= lower + REFLECTION)
                continue;
            int tile = WIDTH * (y & ~7) + 8 * ((column & ~7) + (y & 7)) + (column & 7);
            depth[tile] = (uint16_t)at(out.depth[0], out.depth[1], &out, column);
            if (y + 0.5 < lower)
                color[WIDTH * y + column] = lined && y + 1.5 >= lower ? 0xf800 : 0;
        }
    }
    smooth(cover);
    return out;
}

/* The pixel at the edge is as white as the part of it outside the cover. The rest of
 * the column is black inside and white outside. */
static void check_edge(const struct drawn *cover, int x, int is_lower)
{
    const double *edge = is_lower ? cover->lower : cover->upper;
    double y = at(edge[0], edge[1], cover, x);
    for (int row = (int)y - 3; row <= (int)y + 3; row++) {
        double white = fmin(fmax(y - row, 0), 1);
        int blue = color[WIDTH * row + x] & 31;
        assert(fabs(blue - 31 * (is_lower ? 1 - white : white)) <= 4.5);
    }
}

static void check(const struct edge_cover *cover, int low)
{
    struct drawn drawn = draw(cover, low);
    int seen = 0;
    for (int x = 0; x < WIDTH; x++)
        if (x > drawn.left + 1 && x < drawn.right - 2) {
            check_edge(&drawn, x, 0);
            check_edge(&drawn, x, 1);
            seen++;
        }
    assert(seen > 20);
}

/* The line at the lower edge has no gaps: the pixel at the edge is red as far as the
 * cover fills it, and white below. */
static void check_line(const struct edge_cover *cover)
{
    lined = 1;
    struct drawn drawn = draw(cover, 0);
    for (int x = (int)drawn.left + 2; x < drawn.right - 2; x++) {
        double y = at(drawn.lower[0], drawn.lower[1], &drawn, x);
        uint16_t pixel = color[WIDTH * (int)y + x];
        assert(pixel >> 11 == 31);
        assert(fabs((pixel & 31) - 31 * (1 - (y - (int)y))) <= 4.5);
    }
    lined = 0;
}

enum { SIDE = EDGE_CURVE_SIDE, GREY = 16, WHITE = 31 };

/* The part of its height a cover with such corners starts lower at `along` its side. */
static double drop_of(double along, double reach, double circle)
{
    double x = reach - fmin(along, 1 - along), low = 0, high = reach;
    if (x <= 0)
        return 0;
    for (int i = 0; i < 40; i++) {
        double y = (low + high) / 2;
        double eased = pow(reach, 3) - pow(x, 3) - pow(y, 3);
        double round = reach * (reach * reach - x * x - y * y);
        if (eased * (1 - circle) + round * circle >= 0)
            low = y;
        else
            high = y;
    }
    return reach - low;
}

static void fill_table(uint16_t *table, double reach, double circle)
{
    for (int i = 0; i <= SIDE / 2; i++)
        table[i] = (uint16_t)lround(65536 * drop_of((double)i / SIDE, reach, circle));
}

enum { STRAIGHT = -2 }; /* a column without a curve */

/* A point of a turned cover, and the curve there as Appearance draws it: 0.6 rows and
 * half a column outside. */
static double curve_at(const struct edge_cover *cover, const struct drawn *drawn,
                       double x, double reach, double circle, double *height)
{
    double part = (x - drawn->left) / (drawn->right - drawn->left);
    double away[2] = {160 - cover->z[0] / 65536.0, 160 - cover->z[1] / 65536.0};
    double along = part * away[0] / (part * away[0] + (1 - part) * away[1]);
    double turned = fmin(fabs(away[0] - away[1]) / 4, 1);
    double upper = drawn->upper[0] + (drawn->upper[1] - drawn->upper[0]) * part;
    double lower = drawn->lower[0] + (drawn->lower[1] - drawn->lower[0]) * part;
    double out = 0.5 * turned / (drawn->right - drawn->left);
    along = along < 0.5 ? along + out : along - out;
    *height = lower - upper;
    double drop = drop_of(along, reach, circle);
    return drop > 0 ? drop * *height - 0.6 * turned : STRAIGHT;
}

/* A cover with round corners as Appearance leaves it: blended along its curve, but not
 * along its edges. Pixels less than 3/4 inside keep the depth behind. */
static struct drawn draw_round(const struct edge_cover *cover, double reach,
                               double circle, int low)
{
    struct drawn out = project(cover);
    memset(colors, 0xff, sizeof colors);
    memset(depths, 0xff, sizeof depths);
    for (int x = 0; x < WIDTH; x++) {
        if (x + 0.5 < out.left || x + 0.5 >= out.right)
            continue;
        double upper = at(out.upper[0], out.upper[1], &out, x);
        double lower = at(out.lower[0], out.lower[1], &out, x), height;
        double drop = curve_at(cover, &out, x + 0.5, reach, circle, &height);
        double next = curve_at(cover, &out, x + 1, reach, circle, &height);
        double last = curve_at(cover, &out, x, reach, circle, &height);
        double soft = drop > STRAIGHT ? 1 + fabs(fmax(next, -1) - fmax(last, -1)) : 1;
        for (int y = 0; y < HEIGHT; y++) {
            double middle = y + 0.5;
            if (middle < upper + (x - out.left < low) || middle >= lower + REFLECTION)
                continue;
            int mirrored = middle >= lower;
            double inside = mirrored ? middle - lower - drop
                                     : fmin(middle - upper, lower - middle) - drop;
            double part = drop > STRAIGHT ? fmin(fmax(inside / soft + 0.5, 0), 1) : 1;
            int tile = WIDTH * (y & ~7) + 8 * ((x & ~7) + (y & 7)) + (x & 7);
            uint16_t blue =
                (uint16_t)lround(WHITE * (1 - part) + (mirrored ? GREY * part : 0));
            color[WIDTH * y + x] = (uint16_t)(blue << 11 | blue << 6 | blue);
            if (part >= 0.75)
                depth[tile] = (uint16_t)at(out.depth[0], out.depth[1], &out, x);
        }
    }
    smooth(cover);
    return out;
}

/* How much of a row lies below `y`. */
static double below(double y, int row)
{
    return fmin(fmax(row + 1 - y, 0), 1);
}

/* Along the edges and the flat part of the curve each pixel is as dark as the cover and
 * its reflection fill it. A step of a pixel is wrong by up to 31. */
static void check_round(const struct edge_cover *cover, int radius, int low)
{
    enum { MOST_WRONG = 9 };

    double reach = fmin((radius * 71 + 25) / 50, SIDE / 2) / SIDE;
    double circle = radius > 44 ? (radius - 44) / 20.0 : 0, height;
    uint16_t table[SIDE / 2 + 1];
    fill_table(table, reach, circle);
    drops = table;
    struct drawn drawn = draw_round(cover, reach, circle, low);
    double rise = fabs(drawn.upper[1] - drawn.upper[0]);
    int seen = 0;
    if (rise < 1.25) { /* check_nearly_level has these */
        drops = NULL;
        return;
    }
    for (int x = (int)drawn.left + 1; x < drawn.right - 2; x++) {
        double drop = curve_at(cover, &drawn, x + 0.5, reach, circle, &height);
        double next = curve_at(cover, &drawn, x + 1.5, reach, circle, &height);
        double last = curve_at(cover, &drawn, x - 0.5, reach, circle, &height);
        if (drop > 1.8 || fabs(next - last) > 1.2)
            continue;
        drop = fmax(drop, 0);
        double upper = at(drawn.upper[0], drawn.upper[1], &drawn, x) + drop;
        double lower = at(drawn.lower[0], drawn.lower[1], &drawn, x);
        for (int row = (int)upper - 2; row <= (int)upper + 3; row++)
            assert(fabs((color[WIDTH * row + x] & 31) -
                        WHITE * (1 - below(upper, row))) <= MOST_WRONG);
        for (int row = (int)lower - 4; row <= (int)lower + 4; row++) {
            double dark = 1 - below(lower - drop, row), grey = below(lower + drop, row);
            double wanted = WHITE * (1 - dark - grey) + GREY * grey;
            assert(fabs((color[WIDTH * row + x] & 31) - wanted) <= MOST_WRONG);
        }
        seen++;
    }
    assert(seen > 10);
    /* The steep part of the curve stays, but for the sides. */
    for (int x = (int)drawn.left + 3; x < drawn.right - 3; x++)
        if (curve_at(cover, &drawn, x + 0.5, reach, circle, &height) > 4)
            for (int y = 1; y < HEIGHT; y++)
                assert(color[WIDTH * y + x] == before[WIDTH * y + x]);
    drops = NULL;
}

/* Every radius a theme can set, from a turned cover to one that is nearly level. */
static void check_radii(void)
{
    enum { ONE = 1 << 16, MOST_RADIUS = 64 };

    for (int radius = 1; radius <= MOST_RADIUS; radius++)
        for (int turn = 2; turn <= 40; turn += turn < 8 ? 1 : 8)
            for (int side = -1; side <= 1; side += 2)
                for (int low = 0; low <= (radius < 4 ? 0 : WIDTH); low += WIDTH) {
                    int32_t deep = turn * ONE / 2 * side;
                    int32_t across = (int32_t)(ONE * sqrt(64 * 64 - turn * turn / 4.0));
                    const struct edge_cover cover = {{-across, across},
                                                     {deep, -deep},
                                                     {-80 * ONE, -80 * ONE},
                                                     {47 * ONE, 47 * ONE},
                                                     NULL};
                    check_round(&cover, radius, low);
                }
}

/* The height of the white in a part of a column. */
static double white_in(int x, int first, int last)
{
    double white = 0;
    for (int row = first; row < last; row++)
        white += (color[WIDTH * row + x] & 31) / 31.0;
    return white;
}

/* From one column to the next the edges of a cover that turns level move less than
 * 0.45 rows further than the curve does. The curve of the reflection adds half as much,
 * as it is grey. `low` columns start one row low. */
static void check_even(const struct edge_cover *cover, int radius, int low)
{
    double reach = fmin((radius * 71 + 25) / 50, SIDE / 2) / SIDE;
    double circle = radius > 44 ? (radius - 44) / 20.0 : 0, height;
    uint16_t table[SIDE / 2 + 1];
    fill_table(table, reach, circle);
    drops = table;
    struct drawn drawn = draw_round(cover, reach, circle, low);
    if (fabs(drawn.upper[1] - drawn.upper[0]) < 0.25) { /* level in eighths */
        drops = NULL;
        return;
    }
    int top = (int)fmin(drawn.upper[0], drawn.upper[1]) - 3;
    int bottom = (int)fmin(drawn.lower[0], drawn.lower[1]) - 5;
    for (int x = (int)drawn.left + 1; x < drawn.right - 3; x++) {
        double drop = curve_at(cover, &drawn, x + 0.5, reach, circle, &height);
        double next = curve_at(cover, &drawn, x + 1.5, reach, circle, &height);
        if (drop > 0.8 || next > 0.8)
            continue;
        double curve = fabs(fmax(next, 0) - fmax(drop, 0)), most = 0.45 + curve;
        assert(fabs(white_in(x, top, top + 8) - white_in(x + 1, top, top + 8)) < most);
        assert(fabs(white_in(x, bottom, bottom + 10) -
                    white_in(x + 1, bottom, bottom + 10)) < most + curve / 2);
    }
    drops = NULL;
}

static void check_nearly_level(void)
{
    enum { ONE = 1 << 16, STEPS = 32, LOW = 40 };

    static const int radii[] = {8, 12, 30, 44, 54, 64};

    for (unsigned i = 0; i < sizeof radii / sizeof *radii; i++)
        for (int step = -STEPS; step <= STEPS; step++)
            for (int up = 0; up < 8; up++) {
                int32_t deep = 2 * ONE / STEPS * step, high = 50 * ONE + up * ONE / 8;
                const struct edge_cover cover = {{-50 * ONE, 50 * ONE},
                                                 {deep, -deep},
                                                 {-high, -high},
                                                 {high, high},
                                                 NULL};
                if (!step)
                    continue;
                check_even(&cover, radii[i], 0);
                check_even(&cover, radii[i], LOW);
            }
}

/* A corner halfway between two eighths of a pixel, where the edge code and `project` can
 * round apart. */
static int is_tie(const struct edge_cover *cover)
{
    for (int i = 0; i < 2; i++) {
        double away = 160 - cover->z[i] / 65536.0;
        double eighths = cover->lower[i] / 65536.0 * 160 / away * 8 + 0.5;
        if (fabs(eighths - floor(eighths + 0.5)) < 0.02)
            return 1;
    }
    return 0;
}

/* The lower edge of a square cover that turns level has no step from one column to the
 * next. */
static void check_square_level(void)
{
    enum { ONE = 1 << 16, STEPS = 32 };

    for (int step = -STEPS; step <= STEPS; step++)
        for (int up = 0; up < 16; up++) {
            int32_t deep = 2 * ONE / STEPS * step, high = 50 * ONE + up * ONE / 16;
            const struct edge_cover cover = {{-50 * ONE, 50 * ONE},
                                             {deep, -deep},
                                             {-high, -high},
                                             {high, high},
                                             NULL};
            if (!step || is_tie(&cover))
                continue;
            struct drawn drawn = draw(&cover, 0);
            if (fabs(drawn.lower[1] - drawn.lower[0]) < 0.25) /* level in eighths */
                continue;
            int top = (int)fmin(drawn.lower[0], drawn.lower[1]) - 3;
            for (int x = (int)drawn.left + 2; x < drawn.right - 3; x++)
                assert(fabs(white_in(x, top, top + 8) - white_in(x + 1, top, top + 8)) <
                       0.1);
        }
}

/* A cover at rest stays as it was drawn. So does a corner whose curve is not known. */
static void check_untouched(void)
{
    enum { ONE = 1 << 16 };
    const struct edge_cover level = {{-64 * ONE, 64 * ONE},
                                     {0, 0},
                                     {-80 * ONE, -80 * ONE},
                                     {47 * ONE, 47 * ONE},
                                     NULL};
    struct edge_cover turned = level;
    draw_round(&level, 17.0 / SIDE, 0, 0);
    assert(!memcmp(color, before, sizeof before));
    turned.z[0] = 10 * ONE;
    turned.z[1] = -10 * ONE;
    fills = 0;
    struct drawn drawn = draw_round(&turned, 17.0 / SIDE, 0, 0);
    fills = 1;
    for (int x = (int)drawn.left + 1; x < drawn.left + 6; x++)
        for (int y = 1; y < HEIGHT / 2; y++)
            assert(color[WIDTH * y + x] == before[WIDTH * y + x]);
}

/* Where the two sides lie in a row at `y`, with the curve. A turned cover has it half
 * a column and 0.6 rows outside. */
static void sides_at(const struct edge_cover *cover, const struct drawn *drawn,
                     double y, double reach, double circle, double sides[2])
{
    double away[2] = {160 - cover->z[0] / 65536.0, 160 - cover->z[1] / 65536.0};
    double turned = fmin(fabs(away[0] - away[1]) / 4, 1);
    for (int i = 0; i < 2; i++) {
        double height = drawn->lower[i] - drawn->upper[i];
        double along = fmin(y - drawn->upper[i], drawn->lower[i] - y);
        if (y > drawn->lower[i])
            along = y - drawn->lower[i];
        along = fmin(along + 0.6 * turned, height / 2) / height;
        double inset = drop_of(along, reach, circle) * (drawn->right - drawn->left) *
                       away[!i] / away[i];
        inset = fmax(inset - 0.5 * turned, 0);
        sides[i] = i ? drawn->right - inset : drawn->left + inset;
    }
}

/* Each pixel at an upright side is as dark as the cover fills it. The firmware draws the
 * pixels whose middle is inside, and Appearance blends the curve in those. The
 * upper rows have a nearer cover, half of them only beyond the sides. They stay. */
static void check_sides(const struct edge_cover *cover, int radius)
{
    enum { NEAR_ROWS = 30, NEARER = 9, MOST_WRONG = 6 };

    double reach = fmin((radius * 71 + 25) / 50, SIDE / 2) / SIDE;
    double circle = radius > 44 ? (radius - 44) / 20.0 : 0, sides[2];
    uint16_t table[SIDE / 2 + 1];
    fill_table(table, reach, circle);
    drops = radius ? table : NULL;
    struct drawn drawn = project(cover);
    int top = (int)fmax(drawn.upper[0], drawn.upper[1]) + 3;
    int bottom = (int)fmin(drawn.lower[0], drawn.lower[1]) - 3;
    memset(colors, 0xff, sizeof colors);
    memset(depths, 0xff, sizeof depths);
    for (int y = top - 6; y < bottom + 6 + REFLECTION; y++) {
        sides_at(cover, &drawn, y + 0.5, reach, circle, sides);
        for (int x = 0; x < WIDTH; x++) {
            int tile = WIDTH * (y & ~7) + 8 * ((x & ~7) + (y & 7)) + (x & 7);
            if (y < top + NEAR_ROWS / 2 ||
                (y < top + NEAR_ROWS && (x <= drawn.left || x + 1 >= drawn.right))) {
                depth[tile] = NEARER;
                color[WIDTH * y + x] = (uint16_t)(x * 77 + y);
                continue;
            }
            if (x + 0.5 < drawn.left || x + 0.5 >= drawn.right)
                continue;
            double part = 1;
            if (radius)
                part = fmax(fmin(x + 1, sides[1]) - fmax(x, sides[0]), 0);
            uint16_t blue = (uint16_t)lround(WHITE * (1 - part));
            color[WIDTH * y + x] = (uint16_t)(blue << 11 | blue << 6 | blue);
            if (part >= 0.75)
                depth[tile] = (uint16_t)at(drawn.depth[0], drawn.depth[1], &drawn, x);
        }
    }
    smooth(cover);
    int seen = 0;
    for (int y = top; y < bottom; y++) {
        if (y < top + NEAR_ROWS) {
            assert(!memcmp(&color[WIDTH * y], &before[WIDTH * y], WIDTH * 2));
            continue;
        }
        sides_at(cover, &drawn, y + 0.5, reach, circle, sides);
        for (int i = 0; i < 2; i++) {
            if (fabs(sides[i] - (i ? drawn.right : drawn.left)) > 0.8)
                continue;
            for (int x = (int)sides[i] - 2; x <= (int)sides[i] + 2; x++) {
                double part = fmax(fmin(x + 1, sides[1]) - fmax(x, sides[0]), 0);
                assert(fabs((color[WIDTH * y + x] & 31) - WHITE * (1 - part)) <=
                       MOST_WRONG);
            }
            seen++;
        }
    }
    assert(seen > 10);
    int reflection = (int)fmax(drawn.lower[0], drawn.lower[1]) + 3;
    for (int y = reflection; y < bottom + 6 + REFLECTION; y++) {
        sides_at(cover, &drawn, y + 0.5, reach, circle, sides);
        for (int i = 0; i < 2; i++) {
            int x = (int)sides[i];
            double part = fmax(fmin(x + 1, sides[1]) - fmax(x, sides[0]), 0);
            if (fabs(sides[i] - (i ? drawn.right : drawn.left)) <= 0.8)
                assert(fabs((color[WIDTH * y + x] & 31) - WHITE * (1 - part)) <=
                       MOST_WRONG);
        }
    }
    drops = NULL;
}

static void check_all_sides(void)
{
    enum { ONE = 1 << 16 };

    static const int radii[] = {0, 4, 12, 24, 44, 54, 64};

    for (unsigned i = 0; i < sizeof radii / sizeof *radii; i++)
        for (int turn = -24; turn <= 24; turn += 4)
            for (int off = 0; off < 8; off++) {
                int32_t moved = off * ONE / 8;
                const struct edge_cover cover = {{-60 * ONE + moved, 60 * ONE + moved},
                                                 {turn * ONE, -turn * ONE},
                                                 {-70 * ONE, -70 * ONE},
                                                 {50 * ONE, 50 * ONE},
                                                 NULL};
                check_sides(&cover, radii[i]);
            }
}

/* As it comes to rest the firmware draws the last row in some columns only. The upper
 * edge can still slant by an eighth of a pixel then. */
static void check_half_row(int32_t turn)
{
    enum { ONE = 1 << 16, ROW = HEIGHT / 2 + 47 };
    const struct edge_cover level = {{-64 * ONE, 64 * ONE},
                                     {turn, -turn},
                                     {-80 * ONE - ONE / 16, -80 * ONE - ONE / 16},
                                     {47 * ONE + ONE / 2, 47 * ONE + ONE / 2},
                                     NULL};
    struct drawn drawn = draw(&level, 0);
    assert(drawn.lower[0] == ROW + 0.5 && drawn.lower[1] == ROW + 0.5);
    assert((drawn.upper[0] != drawn.upper[1]) == (turn != 0));
    for (int x = (int)drawn.left; x < WIDTH / 2; x++)
        color[WIDTH * ROW + x] = 0;
    smooth(&level);
    for (int x = 0; x < WIDTH; x++) {
        assert(color[WIDTH * ROW + x] == color[WIDTH * (ROW + 1) + x]);
        assert(color[WIDTH * (ROW - 1) + x] == before[WIDTH * (ROW - 1) + x]);
    }
}

int main(void)
{
    enum { ONE = 1 << 16 };
    const struct edge_cover turned = {{-45 * ONE, 40 * ONE},
                                      {-20 * ONE, 12 * ONE},
                                      {-50 * ONE, -50 * ONE},
                                      {45 * ONE, 45 * ONE},
                                      NULL};
    struct edge_cover other = turned;
    check(&turned, 0);
    check(&turned, WIDTH);
    other.z[0] = 12 * ONE;
    other.z[1] = -20 * ONE;
    check(&other, 0);
    check(&other, WIDTH);
    check_line(&turned);
    check_line(&other);
    check_radii();
    check_untouched();
    check_half_row(0);
    check_half_row(1 << 12);
    check_nearly_level();
    check_square_level();
    check_all_sides();
    same = 2;
    check(&turned, 0);
    check_radii();
    check_all_sides();
    same = 1;
    for (int side = -1; side <= 1; side += 2) { /* partly off the screen */
        other = turned;
        other.x[0] += side * 150 * ONE;
        other.x[1] += side * 150 * ONE;
        check(&other, 0);
    }
    printf("cover edges passed\n");
}
