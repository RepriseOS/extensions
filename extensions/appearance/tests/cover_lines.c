/* SPDX-License-Identifier: GPL-3.0-only */

/* The edges of a round cover in Now Playing, over a picture as the firmware leaves it:
 * the edges in steps, and the curve blended where it is steep. The cover is black, the
 * reflection grey and the rest white, so that a column's sum tells where its edge is. */

#include "../cover_lines.c"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HEIGHT = 240, WHITE = 0xffff, GREY = 0x8410 };

static double upper_line(int x)
{
    return 32.8 + (42.7 - 32.3) * (x - LEFT) / 136;
}

static double lower_line(int x)
{
    return 168.69 + (162.456 - 168.19) * (x - LEFT) / 136;
}

/* A quarter circle or an eased corner of `reach` 65536ths. */
static void make_drops(uint16_t *drops, int reach, int power)
{
    for (int i = 0; i < COVER_CURVE_POINTS; i++) {
        double x = reach - i * 512.0;
        double y = x <= 0 ? reach : pow(pow(reach, power) - pow(x, power), 1.0 / power);
        drops[i] = (uint16_t)(reach - y);
    }
}

/* The turned cover is 135.9 rows high at its left side and 119.8 at its right side. The
 * exact perspective gives the place of a column on the cover. */
static double drawn(const uint16_t *drops, int x, double out)
{
    double across = (x - LEFT + 0.5) / COLUMNS;
    double along = across * 119.8 / ((1 - across) * 135.9 + across * 119.8);
    double point = 128 * (fmin(along, 1 - along) + 0.5 / COLUMNS);
    int i = (int)point;
    double share =
        i >= 64 ? drops[64] : drops[i] + (drops[i + 1] - drops[i]) * (point - i);
    double drop = share / 65536 * (lower_line(x) - upper_line(x));
    return drop < 2 * out ? drop * drop / (4 * out) : drop - out;
}

static double within(double value)
{
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

/* How white the picture is before the edges are smooth. The curve is blended, and the
 * straight part ends in whole rows. */
static double white(int x, int y, double down, double up)
{
    double top = upper_line(x), bottom = lower_line(x);
    if (y < floor(top))
        return 1;
    if (y < floor(bottom + 0.5))
        return (down > 0 ? within(top + down - y) : 0) +
               (up > 0 ? within(y + 1 - bottom + up) : 0);
    return 0.5 + (up > 0 ? 0.5 * within(bottom + up - y) : 0);
}

static uint16_t grey(double part)
{
    unsigned level = (unsigned)lround(part * 31);
    return (uint16_t)(level << 11 | level << 6 | level);
}

static double part_white(uint16_t pixel)
{
    return (pixel >> 11) / 31.0;
}

/* `outside` is the colour beside the cover, WHITE or 0. */
static void check(const uint16_t *drops, uint16_t outside)
{
    uint16_t *before = malloc(ROW * HEIGHT * 2), *after = malloc(ROW * HEIGHT * 2);
    assert(before && after);
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < ROW; x++) {
            if (x < LEFT || x >= LEFT + COLUMNS) {
                before[y * ROW + x] = outside;
                continue;
            }
            double down = drawn(drops, x, 1.1);
            double up = drawn(drops, x, 0.65);
            before[y * ROW + x] = grey(white(x, y, down, up));
        }
    memcpy(after, before, ROW * HEIGHT * 2);
    cover_lines_smooth(after, drops);
    for (int x = 0; x < ROW; x++) {
        int inside = x >= LEFT && x < LEFT + COLUMNS;
        double down = inside ? drawn(drops, x, 1.1) : 9;
        double up = inside ? drawn(drops, x, 0.65) : 9;
        double top = 0, low = 0;
        for (int y = 0; y < HEIGHT; y++) {
            uint16_t now = after[y * ROW + x];
            int near_top = inside && down < 2.01 && y >= floor(upper_line(x) - 0.02) &&
                           y <= upper_line(x) + down + 0.02;
            int near_low = inside && up < 2.01 &&
                           y >= floor(lower_line(x) - up - 0.02) &&
                           y <= lower_line(x) + up + 0.02;
            assert(near_top || near_low || now == before[y * ROW + x]);
            if (y < 100)
                top += part_white(now);
            else if (y < 180)
                low += part_white(now);
        }
        if (inside && down < 1.99)
            assert(fabs(top - (upper_line(x) + down)) < 0.2);
        /* Grey from the reflection's start on, white between it and the cover. */
        if (inside && up < 1.99)
            assert(fabs(low - (2 * up + (180 - lower_line(x) - up) * (16 / 31.0))) <
                   0.25);
    }
    free(before);
    free(after);
}

/* The straight part mixes the pixel at the line with its neighbour across the line. */
static void check_straight(void)
{
    static const uint16_t red = 31 << 11, green = 63 << 5, blue = 31;
    uint16_t column[4 * ROW] = {0};
    column[0] = red, column[ROW] = green, column[2 * ROW] = blue;
    smooth_upper(column, PIXEL + PIXEL / 4, 0, 0);
    assert(column[ROW] == (31 / 4 << 11 | 63 * 3 / 4 << 5));
    column[ROW] = green;
    smooth_lower(column, PIXEL + PIXEL / 4, 0, 0, 0);
    assert(column[ROW] == (31 / 4 << 11 | 63 * 3 / 4 << 5));
    column[ROW] = green;
    smooth_lower(column, PIXEL + PIXEL * 3 / 4, 0, 0, 0);
    assert(column[ROW] == (63 * 3 / 4 << 5 | 31 / 4));
}

/* The parts of a pixel add up to one: white over white stays white. */
static void check_parts(void)
{
    static uint16_t column[8 * ROW];
    for (int i = 0; i < 8 * ROW; i++)
        column[i] = WHITE;
    for (int32_t line = 3 * PIXEL; line < 4 * PIXEL; line += 61)
        for (int32_t drop = 0; drop < FLAT; drop += 499) {
            smooth_upper(column, line, drop, 1);
            smooth_lower(column, line, drop, 1, WHITE);
            for (int row = 0; row < 8; row++)
                assert(column[row * ROW] == WHITE);
        }
}

int main(void)
{
    uint16_t drops[COVER_CURVE_POINTS] = {0};
    check_straight();
    check_parts();
    check(drops, WHITE);
    for (int reach = 512; reach <= 32768; reach += 512) {
        for (int power = 2; power <= 3; power++) {
            make_drops(drops, reach, power);
            check(drops, WHITE);
            /* A large curve shows what is behind the cover in the first column. */
            if (reach >= 8192)
                check(drops, 0);
        }
    }
    puts("cover lines passed");
    return 0;
}
