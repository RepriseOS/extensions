/* SPDX-License-Identifier: GPL-3.0-only */

/* Host contracts for the grid's maths: the box filter against a floating-point
 * box average, the scroll and lift geometry against the rules they implement. */

#include "../geometry.h"
#include "../scale.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(condition)                                                               \
    do {                                                                               \
        if (!(condition)) {                                                            \
            failures++;                                                                \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                     \
        }                                                                              \
    } while (0)

static uint32_t next = 1;

static uint16_t noise(void)
{
    next = next * 1103515245u + 12345u;
    return (uint16_t)(next >> 8);
}

/* The exact box average of the source pixels an output pixel covers, each
 * channel rounded half up. */
static uint16_t reference(const uint16_t *source, int size, int x, int y)
{
    int x0 = x * SCALE_SOURCE / size, x1 = ((x + 1) * SCALE_SOURCE + size - 1) / size;
    int y0 = y * SCALE_SOURCE / size, y1 = ((y + 1) * SCALE_SOURCE + size - 1) / size;
    double r = 0, g = 0, b = 0;
    int n = (x1 - x0) * (y1 - y0);
    for (int sy = y0; sy < y1; sy++)
        for (int sx = x0; sx < x1; sx++) {
            uint16_t p = source[sy * SCALE_SOURCE + sx];
            r += p >> 11;
            g += p >> 5 & 0x3f;
            b += p & 0x1f;
        }
    return (uint16_t)((unsigned)floor(r / n + 0.5) << 11 |
                      (unsigned)floor(g / n + 0.5) << 5 | (unsigned)floor(b / n + 0.5));
}

static void test_scale(void)
{
    static uint16_t source[SCALE_SOURCE * SCALE_SOURCE];
    static uint16_t row[SCALE_MAX], part[SCALE_MAX];
    static const int sizes[] = {GRID_COVER, GRID_LIFT_SIZE};
    for (unsigned int i = 0; i < sizeof source / sizeof source[0]; i++)
        source[i] = noise();
    for (unsigned int s = 0; s < 2; s++) {
        int size = sizes[s];
        struct scale scale;
        scale_init(&scale, size);
        /* Windows of 2 or 3 that overlap, cover the source without a gap and
         * never reach past it: scale_row reads first[i] + span[i] - 1. */
        CHECK(scale.first[0] == 0);
        for (int i = 0; i < size; i++) {
            CHECK(scale.span[i] == 2 || scale.span[i] == 3);
            CHECK(scale.first[i] + scale.span[i] <= SCALE_SOURCE);
            if (i) {
                CHECK(scale.first[i] >= scale.first[i - 1]);
                CHECK(scale.first[i] <= scale.first[i - 1] + scale.span[i - 1]);
            }
        }
        CHECK(scale.first[size - 1] + scale.span[size - 1] == SCALE_SOURCE);
        for (int y = 0; y < size; y++) {
            scale_row(row, &scale, (const uint8_t *)source, SCALE_SOURCE * 2, y, 0,
                      size);
            for (int x = 0; x < size; x++)
                CHECK(row[x] == reference(source, size, x, y));
            int x0 = y % 7, x1 = size - y % 5;
            scale_row(part, &scale, (const uint8_t *)source, SCALE_SOURCE * 2, y, x0,
                      x1);
            for (int x = x0; x < x1; x++)
                CHECK(part[x - x0] == row[x]);
        }
    }
}

static void test_top_row(void)
{
    for (int count = 1; count <= 50; count++) {
        int rows = (count + GRID_COLUMNS - 1) / GRID_COLUMNS;
        for (int top = 0; top < rows; top++)
            for (int index = 0; index < count; index++) {
                int next_top = grid_top_row(top, index), row = index / GRID_COLUMNS;
                CHECK(row >= next_top && row < next_top + GRID_FULL_ROWS);
                CHECK(next_top >= 0);
                CHECK(grid_top_row(next_top, index) == next_top);
                if (row >= top && row < top + GRID_FULL_ROWS)
                    CHECK(next_top == top);
            }
        /* Down to the end by single rows, and back up by two: the selection
         * lands in the lower full row, except at the start of the grid. */
        int top = 0;
        for (int index = 1; index < count; index++) {
            int after = grid_top_row(top, index);
            CHECK(after - top >= 0 && after - top <= 1);
            top = after;
        }
        for (int index = count - 2; index >= 0; index--) {
            int after = grid_top_row(top, index);
            CHECK(top - after >= 0 && top - after <= GRID_FULL_ROWS);
            if (after != top && after)
                CHECK(index / GRID_COLUMNS == after + GRID_FULL_ROWS - 1);
            /* One step back down never moves the grid by more than a row. */
            CHECK(grid_top_row(after, index + 1) - after <= 1);
            top = after;
        }
        CHECK(top == 0);
    }
}

/* The session's window starts at a row the next scroll up shows, or above it,
 * and never moves back on the way down. */
static void test_center(void)
{
    for (int top = 0; top < 50; top++) {
        int first = grid_center(top) - GRID_SESSION_BEHIND;
        CHECK(first >= 0 && first % GRID_COLUMNS == 0);
        CHECK(first <= grid_top_row(top, top * GRID_COLUMNS - (top > 0)) * GRID_COLUMNS);
        CHECK(grid_center(top + 1) >= grid_center(top));
    }
}

static void test_cell(void)
{
    int x, y;
    CHECK(grid_cell(0, 0, &x, &y) && x == GRID_MARGIN && y == GRID_MARGIN);
    CHECK(grid_cell(5, 0, &x, &y) && x == GRID_MARGIN + GRID_PITCH &&
          y == GRID_MARGIN + GRID_PITCH);
    CHECK(grid_cell(8, 0, &x, &y) && y == GRID_MARGIN + 2 * GRID_PITCH);
    CHECK(!grid_cell(12, 0, &x, &y));
    CHECK(!grid_cell(3, 1, &x, &y));
    CHECK(grid_cell(4, 1, &x, &y) && y == GRID_MARGIN);
    CHECK(!grid_cell(-1, 0, &x, &y));
}

static void test_lift_origin(void)
{
    enum { WIDTH = 320, HEIGHT = 220 - GRID_CAPTION };

    for (int index = 0; index < GRID_VISIBLE_COVERS; index++) {
        int x, y, lx, ly;
        CHECK(grid_cell(index, 0, &x, &y));
        grid_lift_origin(x, y, WIDTH, HEIGHT, &lx, &ly);
        /* The edge stays on screen wherever the cell is. */
        CHECK(lx - GRID_EDGE >= 0 && lx + GRID_LIFT_SIZE + GRID_EDGE <= WIDTH);
        CHECK(ly - GRID_EDGE >= 0 && ly + GRID_LIFT_SIZE + GRID_EDGE <= HEIGHT);
        /* grid_top_row keeps the selection in the full rows, and there the
         * lifted cover hides the cover beneath it. */
        if (index < GRID_FULL_ROWS * GRID_COLUMNS) {
            CHECK(lx <= x && lx + GRID_LIFT_SIZE >= x + GRID_COVER);
            CHECK(ly <= y && ly + GRID_LIFT_SIZE >= y + GRID_COVER);
        }
    }
    int lx, ly;
    grid_lift_origin(GRID_MARGIN + GRID_PITCH, GRID_MARGIN + GRID_PITCH, WIDTH, HEIGHT,
                     &lx, &ly);
    CHECK(lx == GRID_MARGIN + GRID_PITCH - GRID_LIFT &&
          ly == GRID_MARGIN + GRID_PITCH - GRID_LIFT);
}

static void test_scrollbar(void)
{
    enum { HEIGHT = 220 - GRID_CAPTION, MINIMUM = 16 };

    int y0, y1;
    CHECK(!grid_scrollbar_span(8, 0, HEIGHT, MINIMUM, &y0, &y1));
    CHECK(grid_scrollbar_span(9, 0, HEIGHT, MINIMUM, &y0, &y1));
    for (int count = 9; count < 400; count += 13) {
        int rows = (count + GRID_COLUMNS - 1) / GRID_COLUMNS, last = -1;
        for (int top = 0; top <= rows - GRID_FULL_ROWS; top++) {
            CHECK(grid_scrollbar_span(count, top, HEIGHT, MINIMUM, &y0, &y1));
            CHECK(y0 >= 0 && y1 <= HEIGHT && y1 - y0 >= MINIMUM + 3);
            CHECK(y0 >= last);
            last = y0;
        }
        CHECK(y1 ==
              HEIGHT); /* the thumb reaches the end of the track at the last row */
    }
}

static uint16_t narrow(uint32_t pixel)
{
    CHECK(pixel >> 24 == 0xff);
    return (uint16_t)((pixel >> 8 & 0xf800) | (pixel >> 5 & 0x07e0) | (pixel >> 3 & 0x1f));
}

static int near(uint16_t a, uint16_t b, int by)
{
    return abs((a >> 11) - (b >> 11)) <= by && abs((a >> 5 & 63) - (b >> 5 & 63)) <= by &&
           abs((a & 31) - (b & 31)) <= by;
}

/* A smooth cover, so a sample's value tells where it was taken. */
static void test_zoom(void)
{
    /* On the heap, so that a read past the cover trips the sanitizer. */
    uint16_t *source = malloc(SCALE_SOURCE * SCALE_SOURCE * 2);
    static uint32_t row[CARD_WIDTH];
    static uint16_t over[CARD_WIDTH];
    for (int x = 0; x < CARD_WIDTH; x++)
        over[x] = (uint16_t)(x * 257);
    for (int y = 0; y < SCALE_SOURCE; y++)
        for (int x = 0; x < SCALE_SOURCE; x++)
            source[y * SCALE_SOURCE + x] = (uint16_t)(x / 4 << 11 | y / 2 << 5 | x / 4);
    for (int progress = 0; progress <= CARD_DONE; progress++) {
        struct card_box box = card_box(progress, 2, 109, 320, 220);
        struct zoom zoom;
        zoom_init(&zoom, box.width, box.height);
        int longest = box.width > box.height ? box.width : box.height;
        double step = (double)SCALE_SOURCE / longest;
        for (int y = 0; y < box.height; y++) {
            zoom_row(row, &zoom, (const uint8_t *)source, SCALE_SOURCE * 2, y, box.width,
                     NULL, 0);
            for (int x = 0; x < box.width; x += 5) {
                int sx = (int)((x + 0.5) * step +
                               (SCALE_SOURCE - box.width * step) / 2);
                int sy = (int)((y + 0.5) * step +
                               (SCALE_SOURCE - box.height * step) / 2);
                CHECK(near(narrow(row[x]), source[sy * SCALE_SOURCE + sx], 1));
            }
        }
        zoom_row(row, &zoom, (const uint8_t *)source, SCALE_SOURCE * 2, 3, box.width,
                 over, CARD_WEIGHT);
        for (int x = 0; x < box.width; x++)
            CHECK(narrow(row[x]) == over[x]);
    }
    for (int i = 0; i < SCALE_SOURCE * SCALE_SOURCE; i++)
        source[i] = 0xffff; /* the fullest channels carry nothing over */
    struct zoom zoom;
    zoom_init(&zoom, CARD_WIDTH, CARD_HEIGHT);
    for (uint32_t weight = 0; weight <= CARD_WEIGHT; weight++) {
        zoom_row(row, &zoom, (const uint8_t *)source, SCALE_SOURCE * 2, 90, CARD_WIDTH,
                 source, weight);
        for (int x = 0; x < CARD_WIDTH; x++)
            CHECK(row[x] == 0xffffffffu);
    }
    free(source);
}

static void test_widen(void)
{
    static uint16_t in[65536];
    static uint32_t out[65536];
    for (int i = 0; i < 65536; i++)
        in[i] = (uint16_t)i;
    for (uint32_t keep = 0; keep <= 256; keep += 32) {
        struct tones tones;
        tones_init(&tones, keep);
        widen(out, in, 65536, &tones);
        for (int i = 0; i < 65536; i++) {
            uint32_t r = i >> 11, g = i >> 5 & 63, b = i & 31;
            r = (r << 3 | r >> 2) * keep >> 8;
            g = (g << 2 | g >> 4) * keep >> 8;
            b = (b << 3 | b >> 2) * keep >> 8;
            /* Green comes from both bytes, each rounded down. */
            uint32_t low = out[i] >> 8 & 0xff;
            CHECK((out[i] & 0xffff00ff) == (0xff000000u | r << 16 | b));
            CHECK(low == g || (keep < 256 && low + 1 == g));
        }
    }
}

static void test_card(void)
{
    enum { WIDTH = 320, HEIGHT = 220 };

    for (int index = 0; index < GRID_FULL_ROWS * GRID_COLUMNS; index++) {
        int x, y;
        CHECK(grid_cell(index, 0, &x, &y));
        grid_lift_origin(x, y, WIDTH, HEIGHT - GRID_CAPTION, &x, &y);
        struct card_box box = card_box(0, x, y, WIDTH, HEIGHT), last = box;
        int in = x < (WIDTH - CARD_WIDTH) / 2, down = y < HEIGHT - CARD_HEIGHT;
        int back = x + GRID_LIFT_SIZE > (WIDTH + CARD_WIDTH) / 2;
        CHECK(box.x == x && box.y == y && box.width == GRID_LIFT_SIZE &&
              box.height == GRID_LIFT_SIZE);
        for (int progress = 1; progress <= CARD_DONE; progress++) {
            box = card_box(progress, x, y, WIDTH, HEIGHT);
            /* On screen, with its edge but at the bottom, where the caption
             * slides out just ahead of it. Every edge moves one way only. */
            int caption =
                HEIGHT - GRID_CAPTION + (GRID_CAPTION * card_grown(progress) >> 8);
            CHECK(box.x >= GRID_EDGE && box.y >= GRID_EDGE);
            CHECK(box.x + box.width + GRID_EDGE <= WIDTH);
            CHECK(box.y + box.height <= caption && box.y + box.height <= HEIGHT);
            struct card_box both = card_union(last, box);
            CHECK(in ? box.x >= last.x : box.x <= last.x);
            CHECK(down ? box.y >= last.y : box.y <= last.y);
            CHECK(back ? both.x + both.width == last.x + last.width
                       : both.x + both.width == box.x + box.width);
            CHECK(both.y + both.height == box.y + box.height);
            last = box;
        }
        CHECK(box.x == (WIDTH - CARD_WIDTH) / 2 && box.y == HEIGHT - CARD_HEIGHT);
        CHECK(box.width == CARD_WIDTH && box.height == CARD_HEIGHT);
    }
    CHECK(card_fade(0) == 0 && card_fade(CARD_DONE) == CARD_WEIGHT);
}

static void test_card_rows(void)
{
    static const int counts[] = {0, 1, 7, 8, 200};

    for (unsigned int c = 0; c < sizeof counts / sizeof counts[0]; c++) {
        int count = counts[c], first = 0, y0, y1, last = 0;
        if (count <= CARD_ROWS)
            CHECK(!card_scrollbar_span(count, 0, 16, &y0, &y1));
        for (int index = 0; index < count; index++) {
            first = card_first_row(first, index);
            CHECK(first >= 0 && index >= first && index < first + CARD_ROWS);
            CHECK(first == 0 || first <= count - CARD_ROWS);
            if (count > CARD_ROWS) {
                CHECK(card_scrollbar_span(count, first, 16, &y0, &y1));
                CHECK(y0 >= 1 && y0 >= last && y1 - y0 >= 16);
                CHECK(y1 <= CARD_ROWS * CARD_ROW - 1);
                last = y0;
            }
        }
        if (count > CARD_ROWS)
            CHECK(y1 == CARD_ROWS * CARD_ROW - 1);
        for (int index = count - 1; index >= 0; index--) {
            first = card_first_row(first, index);
            CHECK(index >= first && index < first + CARD_ROWS);
        }
        CHECK(first == 0);
    }
}

int main(void)
{
    test_scale();
    test_top_row();
    test_center();
    test_cell();
    test_lift_origin();
    test_scrollbar();
    test_zoom();
    test_widen();
    test_card();
    test_card_rows();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    puts("Cover Grid contracts passed");
    return 0;
}
