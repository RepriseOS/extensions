/* SPDX-License-Identifier: GPL-3.0-only */

/* A black cover on white, drawn in steps as the firmware does. Its reflection is
 * white and has the depths of the cover. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fixes/cover_edges.h"

enum { WIDTH = 320, HEIGHT = 240, GUARD = 1024, REFLECTION = 24, FAR = 65535 };

static uint16_t colors[WIDTH * HEIGHT + 2 * GUARD], depths[WIDTH * HEIGHT + 2 * GUARD];
static uint16_t before[WIDTH * HEIGHT];
static uint16_t *const color = colors + GUARD, *const depth = depths + GUARD;

static const struct edge_view view = {160, 160, 160 << 16, 906990};

struct drawn {
    double left, right, upper[2], lower[2], depth[2];
};

static double at(double from, double end, const struct drawn *cover, int x)
{
    return from + (end - from) * (x + 0.5 - cover->left) / (cover->right - cover->left);
}

/* `low` columns start one row low. `corner` is the radius of the upper corners. */
static struct drawn draw(const struct edge_cover *cover, int low, int corner)
{
    struct drawn out;
    double x[2];
    for (int i = 0; i < 2; i++) {
        double away = 160 - cover->z[i] / 65536.0;
        x[i] = WIDTH / 2 + cover->x[i] / 65536.0 * 160 / away;
        out.upper[i] = HEIGHT / 2 + cover->upper[i] / 65536.0 * 160 / away;
        out.lower[i] = HEIGHT / 2 + cover->lower[i] / 65536.0 * 160 / away;
        out.depth[i] = 32767 - 906990 / away;
    }
    out.left = x[0];
    out.right = x[1];
    memset(colors, 0xff, sizeof colors);
    memset(depths, 0xff, sizeof depths);
    for (int column = 0; column < WIDTH; column++) {
        if (column + 0.5 < out.left || column + 0.5 >= out.right)
            continue;
        double upper = at(out.upper[0], out.upper[1], &out, column);
        double lower = at(out.lower[0], out.lower[1], &out, column);
        double side = fmin(column + 0.5 - out.left, out.right - column - 0.5);
        double cut =
            side < corner ? corner - sqrt(corner * corner - pow(corner - side, 2)) : 0;
        if (column - out.left < low)
            upper += 1;
        for (int y = 0; y < HEIGHT; y++) {
            if (y + 0.5 < upper + cut || y + 0.5 >= lower + REFLECTION)
                continue;
            int tile = WIDTH * (y & ~7) + 8 * ((column & ~7) + (y & 7)) + (column & 7);
            depth[tile] = (uint16_t)at(out.depth[0], out.depth[1], &out, column);
            if (y + 0.5 < lower)
                color[WIDTH * y + column] = 0;
        }
    }
    memcpy(before, color, sizeof before);
    const struct edge_surface to = {color, depth, WIDTH, HEIGHT};
    cover_edges_smooth(&to, &view, cover, 1);
    for (int i = 0; i < GUARD; i++) {
        assert(colors[i] == 0xffff && color[WIDTH * HEIGHT + i] == 0xffff);
        assert(depths[i] == FAR && depth[WIDTH * HEIGHT + i] == FAR);
    }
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
    struct drawn drawn = draw(cover, low, 0);
    int seen = 0;
    for (int x = 0; x < WIDTH; x++)
        if (x > drawn.left + 1 && x < drawn.right - 2) {
            check_edge(&drawn, x, 0);
            check_edge(&drawn, x, 1);
            seen++;
        }
    assert(seen > 20);
}

/* The pixels of a round corner stay. The edge between two corners is smooth. */
static void check_corners(const struct edge_cover *cover)
{
    enum { RADIUS = 14 };
    struct drawn drawn = draw(cover, 0, RADIUS);
    int last = (int)drawn.right - 1;
    for (int x = (int)drawn.left + 1; x < drawn.left + RADIUS / 2; x++)
        for (int y = 1; y < HEIGHT; y++) {
            assert(color[WIDTH * y + x] == before[WIDTH * y + x]);
            int other = last - (x - (int)drawn.left - 1);
            assert(color[WIDTH * y + other] == before[WIDTH * y + other]);
        }
    for (int x = (int)drawn.left + RADIUS; x <= drawn.right - RADIUS - 1; x++) {
        check_edge(&drawn, x, 0);
        check_edge(&drawn, x, 1);
    }
}

int main(void)
{
    enum { ONE = 1 << 16 };
    const struct edge_cover turned = {{-45 * ONE, 40 * ONE},
                                      {-20 * ONE, 12 * ONE},
                                      {-50 * ONE, -50 * ONE},
                                      {45 * ONE, 45 * ONE}};
    struct edge_cover other = turned;
    check(&turned, 0);
    check(&turned, WIDTH);
    other.z[0] = 12 * ONE;
    other.z[1] = -20 * ONE;
    check(&other, 0);
    check(&other, WIDTH);
    check_corners(&turned);
    check_corners(&other);
    for (int side = -1; side <= 1; side += 2) { /* partly off the screen */
        other = turned;
        other.x[0] += side * 150 * ONE;
        other.x[1] += side * 150 * ONE;
        check(&other, 0);
    }
    printf("cover edges passed\n");
}
