/* SPDX-License-Identifier: GPL-3.0-only */

#include "glass.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

#ifdef __arm__
#define FAST __attribute__((optimize("O2"), target("arm"), noinline))
#else
#define FAST
#endif

#define CHANNELS 0x07e0f81fu /* the channels of a pixel with room above each */
#define PAIR 0x03ff03ffu     /* red and blue of a cell */
#define RIM_ROWS 7           /* rows that the rim bends */
#define SPILL_ROWS 9         /* rows that take colour from around */
/* A pixel's channels with 5 bits below each: blue at 0, red at 11, green at 21. */
#define BELOW 5
/* The brightness of a pane, of 992, that text of 4.5 : 1 needs. */
#define LIGHT_TEXT_MOST 350
#define DARK_TEXT_LEAST 510

static int clip_to(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

static int root(int value)
{
    int out = 0;
    for (int bit = 1 << 14; bit; bit >>= 1)
        if ((out + bit) * (out + bit) <= value)
            out += bit;
    return out;
}

/* The brightness, of 992, that a colour around has as light. */
static inline int light_of(int most, int floor)
{
    int bright = floor + most * 3 / 2;
    return bright > 992 ? 992 : bright;
}

/* `light` of 255 lies over the pane, and the colours around run into it by `spill`.
 * The cells have the tint already. The sharp picture has not: its share stays as it is,
 * and the cells give way to as much tint as makes the pane even. */
static void set_mix(struct glass_mix *mix, const struct glass_look *look, int clear,
                    int shade, int light, int spill)
{
    int left = (255 - spill) * (255 - light) / 255 * shade / 255; /* of the pane */
    int around = light * look->cast / 255;
    mix->white = (uint8_t)((light - around) * (255 - spill) / 255 >> 2);
    mix->around = (uint8_t)((around * (255 - spill) / 255 + spill) >> 2);
    int whole = (left + 1) >> 2, tint = (look->tint_top + look->tint_bottom) / 2;
    int most = whole * (255 - tint) / 510;
    clear = clear * (left + 1) >> 8;
    clear = clear < most ? clear : most;
    int more = tint < 255 ? (2 * clear * tint + (255 - tint) / 2) / (255 - tint) : 0;
    more = more < whole - 2 * clear ? more : whole - 2 * clear;
    mix->clear = (uint8_t)clear;
    mix->tint = (uint8_t)more;
    mix->stays = (uint8_t)(whole - 2 * clear - more);
    /* What the divisions lose would show as a dark line. */
    int lost = 64 - (255 - spill) * (255 - light) / 255 * (255 - shade) / 255 / 4 -
               whole - mix->white - mix->around;
    if (lost > 0 && (mix->white || mix->around))
        *(mix->white ? &mix->white : &mix->around) += (uint8_t)lost;
}

/* One pixel of light, then a soft glow. `depth` is in 1/32 pixels from the outline. */
static int rim_at(int depth)
{
    return depth < 48 ? 255 - clip_to(depth - 16, 0, 32) * 215 / 32
                      : 40 - clip_to(depth - 48, 0, 96) * 40 / 96;
}

/* The edge of a lens is darker just inside its light. */
static int shade_at(int depth, int shade)
{
    int ring = depth < 40 ? 0 : clip_to(200 - depth, 0, 160) * 255 / 160;
    return 255 - ring * shade / 255;
}

/* How deep a point lies inside a corner of radius `round`, all in 1/32 pixels, negative
 * outside. (x, y) is its distance from the two edges. `far_x` and `far_y` get the
 * direction to the outline, with the length that is returned. */
static int corner_depth(int x, int y, int round, int *far_x, int *far_y, int *far)
{
    if (x < round && y < round) {
        *far_x = round - x;
        *far_y = round - y;
        *far = root(*far_x * *far_x + *far_y * *far_y);
        return round - *far;
    }
    *far = 32;
    *far_x = x < y ? 32 : 0;
    *far_y = x < y ? 0 : 32;
    return x < y ? x : y;
}

void glass_make_shape(struct glass_shape *shape, int round,
                      const struct glass_look *look, int light_text, int soft)
{
    int radius = round > GLASS_EDGE ? round : GLASS_EDGE;
    struct glass_mix middle;
    set_mix(&middle, look, look->clear, 255, 0, 0);
    shape->tint_pair = (uint32_t)(look->tint[0] * 992 / 255) << 16 |
                       (uint32_t)(look->tint[2] * 992 / 255);
    shape->tint_green = (uint32_t)(look->tint[1] * 2016 / 255);
    shape->round = (uint8_t)round;
    shape->soft = (uint8_t)(look->clear ? soft : 0);
    shape->radius = (uint8_t)radius;
    shape->light_text = (uint8_t)light_text;
    /* The sharp picture shows as well, so the blurred one has to make up for it. */
    shape->pull = (uint16_t)(256 * 64 / (middle.stays ? middle.stays : 1));
    for (int i = 0; i < GLASS_DIMS; i++) {
        int seen = LIGHT_TEXT_MOST + 2 * i + 1;
        int less = (seen - LIGHT_TEXT_MOST) * shape->pull / seen;
        shape->dim[i] = (uint8_t)clip_to(256 - less, 0, 255);
    }
    for (int y = 0; y <= radius; y++) {
        struct glass_edge *row = shape->edge[y];
        for (int x = 0; x <= radius; x++) {
            struct glass_edge *edge = &row[x];
            /* The last row and column stand for all that are further inside. */
            int dx, dy, far, middle = 32 * GLASS_RADIUS_MAX * 2;
            int depth = corner_depth(x < radius ? 32 * x + 16 : middle,
                                     y < radius ? 32 * y + 16 : middle, 32 * round, &dx,
                                     &dy, &far);
            edge->cover = (uint8_t)clip_to(depth + 16, 0, 32);
            /* The outermost pixel stays blurred. */
            int clear = look->clear * clip_to(depth - 40, 0, 64) / 64;
            int rim = rim_at(depth);
            int up = far ? 256 * dy / far : 0;
            int side = look->light_side * (256 - up);
            int shade = shade_at(depth, look->shade);
            int spill = clip_to(32 * SPILL_ROWS - depth, 0, 32 * SPILL_ROWS);
            spill = look->spill * spill / (32 * SPILL_ROWS) * spill / (32 * SPILL_ROWS);
            set_mix(&edge->mix[0], look, clear, shade,
                    (side + look->light_top * up) / 256 * rim / 255, spill);
            set_mix(&edge->mix[1], look, clear, shade,
                    (side + look->light_bottom * up) / 256 * rim / 255, spill * 5 / 8);
            /* Bends like the round side of a lens: most at the outline. */
            int zone = 32 * RIM_ROWS, in = clip_to(zone - depth, 0, zone);
            int shift = 4 * look->bend * in / zone * in / zone;
            edge->shift_x = (int8_t)(far ? shift * dx / far : 0);
            edge->shift_y = (int8_t)(far ? shift * dy / far : 0);
        }
        int start = 0, flat = radius;
        while (start < radius && !row[start].cover)
            start++;
        while (flat > start && !memcmp(&row[flat - 1], &row[radius], sizeof *row))
            flat--;
        for (int x = 1; x <= GLASS_CELL; x++)
            row[radius + x] = row[radius];
        shape->start[y] = (uint8_t)start;
        shape->flat[y] = (uint8_t)flat;
    }
    for (int i = 0; i < GLASS_LEVELS; i++) {
        /* The further below the strongest channel, the less: 5 / 4 of it. */
        int most = 8 * i + 4;
        int part = 5 * 64 * light_of(most, look->floor * 992 / 255) / most;
        shape->apart[i] = (uint16_t)clip_to(part, 0, 0xffff);
    }
    for (int y = 0; y <= round + GLASS_SOFT; y++)
        for (int x = 0; x <= round + GLASS_SOFT; x++) {
            int dx = round + GLASS_SOFT - x, dy = round + GLASS_SOFT - y;
            int out = root(256 * (dx * dx + dy * dy)) - 16 * round;
            int part = clip_to(16 * GLASS_SOFT - out, 0, 16 * GLASS_SOFT);
            part = part * part / (16 * GLASS_SOFT) * look->shadow / (16 * GLASS_SOFT);
            shape->shadow[y][x] = (uint8_t)part;
        }
}

/* The pattern that hides the steps between two colours, in the bits below a channel. */
#define STEP(n) ((uint32_t)(2 * (n) + 1) * 0x00200801u)
static const uint32_t dither[4][4] = {{STEP(0), STEP(8), STEP(2), STEP(10)},
                                      {STEP(12), STEP(4), STEP(14), STEP(6)},
                                      {STEP(3), STEP(11), STEP(1), STEP(9)},
                                      {STEP(15), STEP(7), STEP(13), STEP(5)}};

static inline uint32_t apart(uint32_t pixel)
{
    return (pixel | pixel << 16) & CHANNELS;
}

/* The full value with the pattern would run over, so cells stay one step below it. */
static inline uint16_t finish(uint32_t channels, uint32_t pattern)
{
    channels = (channels + pattern) >> BELOW & CHANNELS;
    return (uint16_t)(channels | channels >> 16);
}

static inline uint32_t join(uint32_t red_blue, uint32_t green)
{
    return (red_blue & 0x3ff) | red_blue >> 16 << 11 | green << 21;
}

/* Four of the 16 pixels of each cell, spread like the pattern of the glow so that it
 * averages out. Cells outside the picture repeat its edge. */
FAST static void read_cells(const uint16_t *picture, int width, int height, int stride,
                            int left, int top, int columns, int rows,
                            struct glass_work *work)
{
    int first = left < 0 ? (-left + GLASS_CELL - 1) / GLASS_CELL : 0;
    int last = (width - left) / GLASS_CELL;
    if (last > columns)
        last = columns;
    for (int row = 0; row < rows; row++) {
        struct glass_cell *cell = work->cells[row];
        int y = clip_to(top + row * GLASS_CELL, 0, height - GLASS_CELL);
        const uint16_t *from = picture + y * stride + left + first * GLASS_CELL;
        for (int column = first; column < last; column++, from += GLASS_CELL) {
            uint32_t sum = apart(from[0]) + apart(from[stride + 2]) +
                           apart(from[2 * stride + 1]) + apart(from[3 * stride + 3]);
            /* Two bits more than a pixel has: green 8, red and blue 7. */
            cell[column].red_blue = (sum & 0x7f) | (sum >> 11 & 0x7f) << 16;
            cell[column].green = sum >> 21;
        }
        for (int column = 0; column < first; column++)
            cell[column] = cell[first];
        for (int column = last; column < columns; column++)
            cell[column] = cell[last - 1];
    }
}

/* 1 2 1 in both directions. The sums gain 4 bits, so nothing is rounded off. */
FAST static void blur_cells(struct glass_work *work, int columns, int rows)
{
    for (int row = 0; row < rows; row++) {
        struct glass_cell *cell = work->cells[row], before = cell[0], here = cell[0];
        for (int column = 0; column < columns; column++) {
            struct glass_cell after = cell[column + 1 < columns ? column + 1 : column];
            cell[column].red_blue =
                before.red_blue + 2 * here.red_blue + after.red_blue;
            cell[column].green = before.green + 2 * here.green + after.green;
            before = here;
            here = after;
        }
    }
    for (int column = 0; column < columns; column++) {
        struct glass_cell before = work->cells[0][column], here = before;
        for (int row = 0; row < rows; row++) {
            struct glass_cell after =
                work->cells[row + 1 < rows ? row + 1 : row][column];
            struct glass_cell *cell = &work->cells[row][column];
            cell->red_blue = before.red_blue + 2 * here.red_blue + after.red_blue;
            cell->green = before.green + 2 * here.green + after.green;
            before = here;
            here = after;
        }
    }
}

/* The colours above, beside and below the pane as light: strong and bright. `rows` are
 * the ones a line of them is mixed from. */
FAST static void color_around(struct glass_work *work, int columns,
                              const uint8_t rows[3], struct glass_cell *to,
                              const struct glass_shape *shape, int floor)
{
    const struct glass_cell *a = work->cells[rows[0]], *b = work->cells[rows[1]];
    const struct glass_cell *c = work->cells[rows[2]];
    for (int column = 0; column < columns; column++) {
        int left = column < 2 ? 0 : column - 2;
        int right = column + 2 < columns ? column + 2 : columns - 1;
        /* Of 32 parts of 11 bits each: a channel fits 16. */
        uint32_t pair = 2 * (a[column].red_blue >> 1 & 0x07ff07ffu) +
                        (a[left].red_blue >> 1 & 0x07ff07ffu) +
                        (a[right].red_blue >> 1 & 0x07ff07ffu) +
                        (b[left].red_blue >> 1 & 0x07ff07ffu) +
                        (b[right].red_blue >> 1 & 0x07ff07ffu) +
                        2 * (c[column].red_blue >> 1 & 0x07ff07ffu);
        uint32_t green = 2 * a[column].green + a[left].green + a[right].green +
                         b[left].green + b[right].green + 2 * c[column].green;
        int red = (int)(pair >> 19), blue = (int)(pair & 0xffff) >> 3;
        /* Green on the scale of the others: 63 steps of 16 become 992. */
        int grass = (int)green >> 5;
        grass -= grass >> 6;
        int most = red > blue ? red : blue;
        most = most > grass ? most : grass;
        int bright = light_of(most, floor), scale = shape->apart[most >> 3];
        red = clip_to(bright - ((most - red) * scale >> 8), 0, 992);
        blue = clip_to(bright - ((most - blue) * scale >> 8), 0, 992);
        grass = clip_to(bright - ((most - grass) * scale >> 8), 0, 992);
        to[column].red_blue = (uint32_t)red << 16 | (uint32_t)blue;
        to[column].green = (uint32_t)(grass * 2 + (grass >> 5));
    }
}

/* Saturation and tint, for each cell. Where the picture is too bright for light text,
 * or too dark for dark text, it comes back to what the text can be read on. */
FAST static void color_cells(struct glass_work *work, int columns, int rows, int height,
                             const struct glass_look *look,
                             const struct glass_shape *shape)
{
    int light_text = shape->light_text;
    int vivid = look->vivid - 128;
    for (int row = 0; row < rows; row++) {
        int y = clip_to((row - GLASS_AROUND) * GLASS_CELL + 2, 0, height - 1);
        int tint =
            look->tint_top + (look->tint_bottom - look->tint_top) * y / (height - 1);
        /* Of 64: a channel and its part fit 16 bits. */
        uint32_t adds = (uint32_t)(tint + 2) >> 2, stays = 64 - adds;
        uint32_t add_pair = shape->tint_pair * adds;
        uint32_t add_green = shape->tint_green * adds;
        struct glass_cell *cell = work->cells[row];
        for (int column = 0; column < columns; column++, cell++) {
            /* From 11 bits for red and blue and 12 for green. */
            int red = (int)(cell->red_blue >> 17),
                blue = (int)(cell->red_blue & 0xffff) >> 1;
            int green = (int)cell->green >> 1;
            int grey = (4 * red + 5 * green + 2 * blue) >> 4; /* as red and blue */
            red += (red - grey) * vivid >> 7;
            blue += (blue - grey) * vivid >> 7;
            green += (green - 2 * grey) * vivid >> 7;
            /* Green looks brighter than its part of the grey. */
            int seen = light_text && 2 * green > 5 * grey ? 2 * green / 5 : grey;
            if (light_text && seen > LIGHT_TEXT_MOST) {
                int stays = shape->dim[(seen - LIGHT_TEXT_MOST) >> 1];
                red = red * stays >> 8;
                blue = blue * stays >> 8;
                green = green * stays >> 8;
            } else if (!light_text && grey < DARK_TEXT_LEAST) {
                int more = (DARK_TEXT_LEAST - grey) * shape->pull >> 8;
                red += more;
                blue += more;
                green += 2 * more;
            }
            /* Out of range only for strong colours. */
            if ((unsigned)red > 992 || (unsigned)blue > 992 || (unsigned)green > 2016) {
                red = clip_to(red, 0, 992);
                blue = clip_to(blue, 0, 992);
                green = clip_to(green, 0, 2016);
            }
            cell->red_blue =
                (((uint32_t)red << 16 | (uint32_t)blue) * stays + add_pair) >> 6 & PAIR;
            cell->green = ((uint32_t)green * stays + add_green) >> 6;
        }
    }
}

/* A line of cells at `y` in quarter pixels of the pane, ready for finish().
 * It is mixed as `mix` says, but for the sharp picture. */
FAST static void make_line(struct glass_work *work, int first, int last, int rows,
                           int y, const struct glass_mix *mix,
                           const struct glass_cell *around,
                           const struct glass_shape *shape)
{
    uint32_t stays = mix->stays, by = mix->around;
    uint32_t white_pair = 0x03e003e0u * mix->white + shape->tint_pair * mix->tint;
    uint32_t white_green = 2016u * mix->white + shape->tint_green * mix->tint;
    y = clip_to(y + 4 * GLASS_AROUND * GLASS_CELL - 6, 0, (rows - 1) * 16 - 1);
    const struct glass_cell *a = work->cells[y >> 4], *b = work->cells[(y >> 4) + 1];
    uint32_t v = (uint32_t)y & 15;
    if (stays == 64) {
        for (int column = first; column <= last; column++) {
            uint32_t red_blue = (a[column].red_blue << 4) +
                                v * (b[column].red_blue - a[column].red_blue);
            uint32_t green =
                (a[column].green << 4) + v * (b[column].green - a[column].green);
            work->line[column] = join(red_blue >> 4 & PAIR, green >> 4);
        }
        return;
    }
    for (int column = first; column <= last; column++) {
        uint32_t red_blue = ((a[column].red_blue << 4) +
                             v * (b[column].red_blue - a[column].red_blue)) >>
                                4 &
                            PAIR;
        uint32_t green =
            ((a[column].green << 4) + v * (b[column].green - a[column].green)) >> 4;
        red_blue = red_blue * stays + white_pair;
        green = green * stays + white_green;
        if (by) {
            red_blue += around[column].red_blue * by;
            green += around[column].green * by;
        }
        work->line[column] = join(red_blue >> 6 & PAIR, green >> 6);
    }
}

/* The mean of two sets of channels. The bit each channel loses is below the pattern. */
static inline uint32_t mean(uint32_t a, uint32_t b)
{
    return (a & b) + ((a ^ b) >> 1 & ~0x00100400u);
}

/* The pixels between the middles of cells `cell` and `last`, four for each. */
FAST static void draw_line(uint16_t *to, const uint32_t *cell, int count,
                           const uint32_t *pattern)
{
    uint32_t d0 = pattern[0], d1 = pattern[1], d2 = pattern[2], d3 = pattern[3];
    uint32_t a = *cell++;
    while (count-- > 0) {
        uint32_t b = *cell++;
        if (a == b) {
            to[0] = finish(a, d0);
            to[1] = finish(a, d1);
            to[2] = finish(a, d2);
            to[3] = finish(a, d3);
        } else {
            uint32_t half = mean(a, b);
            to[0] = finish(a, d0);
            to[1] = finish(mean(a, half), d1);
            to[2] = finish(half, d2);
            to[3] = finish(mean(half, b), d3);
        }
        a = b;
        to += 4;
    }
}

/* The same with a part of the picture as it was, `clear` of 32. */
FAST static void draw_line_clear(uint16_t *to, const uint32_t *cell, int count,
                                 const uint32_t *pattern, uint32_t clear)
{
    uint32_t d0 = pattern[0], d1 = pattern[1], d2 = pattern[2], d3 = pattern[3];
    uint32_t a = *cell++;
    while (count-- > 0) {
        uint32_t b = *cell++, half = mean(a, b);
        to[0] = finish(a + apart(to[0]) * clear, d0);
        to[1] = finish(mean(a, half) + apart(to[1]) * clear, d1);
        to[2] = finish(half + apart(to[2]) * clear, d2);
        to[3] = finish(mean(half, b) + apart(to[3]) * clear, d3);
        a = b;
        to += 4;
    }
}

/* `count` pixels of a round end from (x, y) of the pane on. `edge` goes by `step`: 1 at
 * the left end, -1 at the right one. `low` of 8 is the part of the lower colours. */
FAST static void draw_ring(uint16_t *to, int count, const struct glass_work *work,
                           int x, int y, const struct glass_edge *edge, int step,
                           int below, uint32_t low, const uint32_t *pattern,
                           unsigned phase, const struct glass_shape *shape)
{
    uint32_t high = 8 - low; /* of the two colours */
    uint32_t tint_pair = shape->tint_pair, tint_green = shape->tint_green;
    x = 4 * x + 4 * GLASS_AROUND * GLASS_CELL - 6;
    y = 4 * y + 4 * GLASS_AROUND * GLASS_CELL - 6;
    uint32_t blurred = 0, blurred_green = 0, around = 0, around_green = 0;
    for (int i = 0; i < count; i++, to++, x += 4, edge += step) {
        /* The blurred picture changes slowly: one look-up does for two pixels. */
        if (!(i & 1)) {
            int at_x = x - step * edge->shift_x;
            int at_y = below ? y + edge->shift_y : y - edge->shift_y;
            const struct glass_cell *a = &work->cells[at_y >> 4][at_x >> 4];
            const struct glass_cell *b = a + GLASS_COLUMNS;
            /* Of 8, so that the four parts of a channel fit its 16 bits. */
            uint32_t u = (uint32_t)at_x >> 1 & 7, v = (uint32_t)at_y >> 1 & 7;
            uint32_t uv = u * v, right = 8 * u - uv, down = 8 * v - uv;
            uint32_t left = 64 - 8 * u - down;
            blurred = (a[0].red_blue * left + a[1].red_blue * right +
                       b[0].red_blue * down + b[1].red_blue * uv) >>
                          6 &
                      PAIR;
            blurred_green = (a[0].green * left + a[1].green * right +
                             b[0].green * down + b[1].green * uv) >>
                            6;
            const struct glass_cell *top = &work->around[0][(x + 8) >> 4];
            const struct glass_cell *bottom = top + GLASS_COLUMNS;
            around = (top->red_blue * high + bottom->red_blue * low) >> 3 & PAIR;
            around_green = (top->green * high + bottom->green * low) >> 3;
        }
        const struct glass_mix *mix = &edge->mix[below];
        uint32_t red_blue = (blurred * mix->stays + 0x03e003e0u * mix->white +
                             around * mix->around + tint_pair * mix->tint) >>
                                6 &
                            PAIR;
        uint32_t green = (blurred_green * mix->stays + 2016u * mix->white +
                          around_green * mix->around + tint_green * mix->tint) >>
                         6;
        uint32_t color = join(red_blue, green), dots = pattern[phase++ & 3];
        color += apart(*to) * mix->clear;
        uint32_t pixel = finish(color, dots), cover = edge->cover;
        if (cover < 32)
            pixel = finish(apart(pixel) * cover + apart(*to) * (32 - cover), dots);
        *to = (uint16_t)pixel;
    }
}

/* Darkens the pixels from `x` to `end` of a row by `dark` of 256. The pattern also hides
 * the steps between two of the 32 parts that a pixel has room for. */
FAST static void darken(uint16_t *row, int x, int end, int width, uint32_t dark,
                        const uint32_t *pattern)
{
    x = x < 0 ? 0 : x;
    end = end < width ? end : width;
    for (; x < end; x++)
        row[x] = finish(apart(row[x]) *
                            (32 - ((dark + (pattern[(x + 1) & 3] >> 2 & 7)) >> 3)),
                        pattern[x & 3]);
}

/* The first pixel that the pane covers whole, in the row `y` from its edge. */
static int first_whole(const struct glass_shape *shape, int y)
{
    y = y < shape->radius ? y : shape->radius;
    int x = shape->start[y];
    while (x < shape->radius && shape->edge[y][x].cover < 32)
        x++;
    return x;
}

/* The clear part of the picture is put out of focus where it is, by two running means
 * across and two down. A mean of 4 and one of 8 pixels make a bell of 11. The sums keep
 * a channel's room above it, so all channels are added at once. The first and
 * last row show no clear part and stay. */
#define SOFT_INSET 1
#define ROUNDING 0x00200801u /* the lowest bit of each channel */

struct blur {
    int first, second, reach; /* the two lengths, and pixels on each side */
    unsigned shift;           /* of their product */
};
static const struct blur blurs[GLASS_SOFTEST] = {
    {4, 2, 2, 3}, {4, 4, 3, 4}, {8, 4, 5, 5}};

FAST static void soften_row(uint16_t *row, int from, int end, int width,
                            const struct blur *blur)
{
    uint32_t last[8] = {0}, sums[4] = {0}, one = 0, two = 0;
    uint32_t half = ROUNDING << (blur->shift - 1);
    unsigned first = (unsigned)blur->first - 1, second = (unsigned)blur->second - 1;
    unsigned shift = blur->shift;
    int reach = blur->reach;
    for (int x = from - reach; x < end + reach; x++) {
        uint32_t in = apart(row[clip_to(x, 0, width - 1)]);
        uint32_t *was = &last[(unsigned)x & first], *sum = &sums[(unsigned)x & second];
        one += in - *was;
        *was = in;
        two += one - *sum;
        *sum = one;
        if (x >= from + reach) {
            uint32_t out = (two + half) >> shift & CHANNELS;
            row[x - reach] = (uint16_t)(out | out >> 16);
        }
    }
}

/* The same down, for the columns of a pane. */
FAST static void soften_columns(uint16_t *picture, int width, int height, int stride,
                                const struct glass_rect *at,
                                const struct glass_shape *shape,
                                const struct blur *blur, struct glass_work *work)
{
    uint32_t half = ROUNDING << (blur->shift - 1);
    int reach = blur->reach, shift = (int)blur->shift;
    int left = at->left < 0 ? 0 : at->left;
    int right = at->left + at->width < width ? at->left + at->width : width;
    for (; left < right; left += GLASS_STRIP) {
        int count = right - left < GLASS_STRIP ? right - left : GLASS_STRIP;
        uint32_t one[GLASS_STRIP] = {0}, two[GLASS_STRIP] = {0};
        memset(work->last, 0, sizeof work->last);
        memset(work->sums, 0, sizeof work->sums);
        for (int y = SOFT_INSET - reach; y < at->height - SOFT_INSET + reach; y++) {
            const uint16_t *in =
                picture + clip_to(at->top + y, 0, height - 1) * stride + left;
            uint32_t *was = work->last[y & (blur->first - 1)];
            uint32_t *sum = work->sums[y & (blur->second - 1)];
            for (int x = 0; x < count; x++) {
                uint32_t pixel = apart(in[x]);
                one[x] += pixel - was[x];
                was[x] = pixel;
                two[x] += one[x] - sum[x];
                sum[x] = one[x];
            }
            int to = y - reach,
                ey = at->height - 1 - to < to ? at->height - 1 - to : to;
            if (to < SOFT_INSET)
                continue;
            int inset = first_whole(shape, ey);
            int x = clip_to(at->left + inset - left, 0, count);
            int end = clip_to(at->left + at->width - inset - left, 0, count);
            uint16_t *out = picture + (at->top + to) * stride + left;
            for (; x < end; x++) {
                uint32_t mean = (two[x] + half) >> shift & CHANNELS;
                out[x] = (uint16_t)(mean | mean >> 16);
            }
        }
    }
}

static void soften(uint16_t *picture, int width, int height, int stride,
                   const struct glass_rect *at, const struct glass_shape *shape,
                   struct glass_work *work)
{
    const struct blur *blur = &blurs[shape->soft - 1];
    for (int y = SOFT_INSET; y < at->height - SOFT_INSET; y++) {
        int ey = at->height - 1 - y < y ? at->height - 1 - y : y;
        int inset = first_whole(shape, ey);
        soften_row(picture + (at->top + y) * stride,
                   clip_to(at->left + inset, 0, width),
                   clip_to(at->left + at->width - inset, 0, width), width, blur);
    }
    soften_columns(picture, width, height, stride, at, shape, blur, work);
}

/* The shadow outside the pane: a clear pane would show one below it. */
static void draw_shadow(uint16_t *picture, int width, int height, int stride,
                        const struct glass_rect *at, const struct glass_shape *shape)
{
    int full = shape->round + GLASS_SOFT;
    int left = at->left - GLASS_SOFT, right = at->left + at->width + GLASS_SOFT - 1;
    int top = at->top - GLASS_SOFT + GLASS_DOWN;
    int bottom = at->top + at->height + GLASS_SOFT + GLASS_DOWN - 1;
    for (int y = clip_to(top, 0, height); y <= bottom && y < height; y++) {
        int ey = y - top < bottom - y ? y - top : bottom - y;
        const uint8_t *parts = shape->shadow[ey < full ? ey : full];
        const uint32_t *pattern = dither[y & 3];
        uint16_t *row = picture + y * stride;
        int in_pane = y >= at->top && y < at->top + at->height, ends = full;
        if (in_pane) {
            int py = y - at->top;
            py = at->height - 1 - py < py ? at->height - 1 - py : py;
            ends = first_whole(shape, py) + GLASS_SOFT;
        }
        for (int i = 0; i < ends; i++) {
            if (!parts[i])
                continue;
            darken(row, left + i, left + i + 1, width, parts[i], pattern);
            darken(row, right - i, right - i + 1, width, parts[i], pattern);
        }
        if (!in_pane && parts[full])
            darken(row, left + full, right + 1 - full, width, parts[full], pattern);
    }
}

void glass_draw(uint16_t *picture, int width, int height, int stride,
                const struct glass_rect *at, const struct glass_shape *shape,
                const struct glass_look *look, struct glass_work *work)
{
    int columns = (at->width + GLASS_CELL - 1) / GLASS_CELL + 2 * GLASS_AROUND;
    int rows = (at->height + GLASS_CELL - 1) / GLASS_CELL + 2 * GLASS_AROUND;
    int radius = shape->radius, around = GLASS_AROUND * GLASS_CELL;
    /* What of a row is in the picture. */
    int seen = at->left < 0 ? -at->left : 0;
    int seen_end = at->left + at->width > width ? width - at->left : at->width;
    if (at->width > GLASS_WIDTH || rows > GLASS_ROWS || seen >= seen_end ||
        at->top < 0 || at->top + at->height > height || at->width < 2 * radius + 8 ||
        at->height < 2 * radius || at->height < 2)
        return;
    read_cells(picture, width, height, stride, at->left - around, at->top - around,
               columns, rows, work);
    blur_cells(work, columns, rows);
    if (look->cast || look->spill) {
        /* A row of cells outside the edge, one further out or up, and the edge itself. */
        const uint8_t top[3] = {0, 1, GLASS_AROUND};
        const uint8_t bottom[3] = {(uint8_t)(rows - 7), (uint8_t)(rows - 2),
                                   (uint8_t)(rows - 4)};
        int floor = look->floor * 992 / 255;
        color_around(work, columns, top, work->around[0], shape, floor);
        color_around(work, columns, bottom, work->around[1], shape, floor);
    }
    color_cells(work, columns, rows, at->height, look, shape);
    if (shape->soft)
        soften(picture, width, height, stride, at, shape, work);
    if (look->shadow)
        draw_shadow(picture, width, height, stride, at, shape);
    /* The cells that a line needs in the widest row. */
    int widest = radius;
    for (int y = 0; y <= radius; y++)
        widest = shape->flat[y] < widest ? shape->flat[y] : widest;
    int line_first = (widest + 1) / GLASS_CELL + GLASS_AROUND;
    int line_last = (at->width - widest - 2) / GLASS_CELL + GLASS_AROUND;
    int whole = seen_end - seen == at->width;
    int spare = -1; /* the row that can have the line of the one above */
    /* 8 * y / height, counted: a division is a call on this CPU, a slow one. */
    int low = 0, eighths = 0;
    for (int y = 0; y < at->height; y++) {
        int below = y >= at->height - radius, ey = below ? at->height - 1 - y : y;
        ey = ey < radius ? ey : radius;
        const struct glass_edge *edges = shape->edge[ey], *flat = &edges[radius];
        const uint32_t *dots = dither[(at->top + y) & 3];
        uint16_t *shown = picture + (at->top + y) * stride + at->left + seen, *row;
        size_t bytes = (size_t)(seen_end - seen) * sizeof *row;
        const struct glass_mix *mix = &flat->mix[below];
        for (; eighths >= at->height; eighths -= at->height)
            low++;
        eighths += 8;
        if (ey < SPILL_ROWS && ey < radius) {
            make_line(work, line_first, line_last, rows,
                      4 * y + (below ? flat->shift_y : -flat->shift_y), mix,
                      work->around[below], shape);
        } else if (y == spare) {
            spare = -1;
        } else {
            make_line(work, line_first, line_last, rows, 4 * y + 2, mix,
                      work->around[below], shape);
            spare = y + 1;
        }
        /* The straight part goes from the middle of one cell to that of another. */
        int first = (shape->flat[ey] + 1) / GLASS_CELL;
        int last = (at->width - shape->flat[ey] - 2) / GLASS_CELL;
        int from = first * GLASS_CELL + 2, to = last * GLASS_CELL + 2;
        uint32_t pattern[4];
        for (int i = 0; i < 4; i++)
            pattern[i] = dots[(at->left + from + i) & 3];
        if (whole) {
            row = shown;
        } else {
            row = work->row;
            memcpy(row + seen, shown, bytes);
        }
        const uint32_t *line = &work->line[first + GLASS_AROUND];
        if (mix->clear)
            draw_line_clear(row + from, line, last - first, pattern, mix->clear);
        else
            draw_line(row + from, line, last - first, pattern);
        int start = shape->start[ey];
        draw_ring(row + start, from - start, work, start, y, &edges[start], 1, below,
                  (uint32_t)low, dots, (unsigned)(at->left + start), shape);
        draw_ring(row + to, at->width - start - to, work, to, y,
                  &edges[at->width - 1 - to], -1, below, (uint32_t)low, dots,
                  (unsigned)(at->left + to), shape);
        if (!whole)
            memcpy(shown, row + seen, bytes);
    }
}

/* a and b by `part` of 255. */
static int between(int a, int b, int part)
{
    return a + (b - a) * part / 255;
}

/* How deep a pixel lies inside a rounded rectangle, in 1/32 pixels, negative outside,
 * and how far its nearest edge faces up or down, of 256. */
static int depth_of(const struct glass_selection *s, int x, int y, int *up)
{
    int dx, dy, far;
    x = x < s->width - 1 - x ? x : s->width - 1 - x;
    y = y < s->height - 1 - y ? y : s->height - 1 - y;
    int depth = corner_depth(32 * x + 16, 32 * y + 16, 32 * s->radius, &dx, &dy, &far);
    *up = far ? 256 * dy / far : 0;
    return depth;
}

uint32_t glass_selection_color(const struct glass_selection *s, int x, int y)
{
    const struct glass_look *look = &s->look;
    int up;
    int depth = depth_of(s, x, y, &up), cover = clip_to(depth + 16, 0, 32) * 255 / 32;
    int below = 2 * y >= s->height;
    int tint =
        look->tint_top + (look->tint_bottom - look->tint_top) * y / (s->height - 1);
    int light = (look->light_side * (256 - up) +
                 (below ? look->light_bottom : look->light_top) * up) /
                256 * rim_at(depth) / 255;
    int shade = shade_at(depth, look->shade);
    uint32_t color = 0xff;
    for (int c = 0; c < 3; c++) {
        int bar = between(s->under[c], look->tint[c], tint) * shade / 255;
        color = color << 8 |
                (uint32_t)between(s->under[c], between(bar, 255, light), cover);
    }
    return color;
}

/* How far `at` lies outside the straight part of a side of `length`. */
static int past(int at, int length, int radius)
{
    return at < radius ? radius - at : at > length - radius ? at - length + radius : 0;
}

/* The part of pixel (x, y) in a bar that is `length` quarter pixels long, of 16.
 * `radius` is in eighths of a pixel. */
static int bar_part(int x, int y, int length, int height, int radius)
{
    int inside = 0;
    for (int i = 0; i < 16; i++) {
        int px = 8 * x + 2 * (i & 3) + 1, py = 8 * y + 2 * (i >> 2) + 1;
        int dx = past(px, 2 * length, radius), dy = past(py, 8 * height, radius);
        inside += px < 2 * length && dx * dx + dy * dy <= radius * radius;
    }
    return inside;
}

/* A colour, alpha in its upper byte, over a pixel of the layer. */
static uint32_t lay(uint32_t under, const uint8_t color[3], unsigned alpha)
{
    if (!alpha)
        return under;
    if (under >> 24 == 255) {
        /* v / 255 of v up to 255 * 255, as every channel of an opaque pixel has. */
        uint32_t out = 0xff;
        for (int shift = 16, c = 0; c < 3; c++, shift -= 8) {
            unsigned v = color[c] * alpha + (under >> shift & 255) * (255 - alpha);
            out = out << 8 | (v + 1 + (v >> 8)) >> 8;
        }
        return out;
    }
    unsigned below = (under >> 24) * (255 - alpha) / 255, all = alpha + below;
    if (!all)
        return 0;
    uint32_t out = all << 24;
    for (int c = 0; c < 3; c++) {
        unsigned was = under >> (16 - 8 * c) & 255;
        out |= (color[c] * alpha + was * below) / all << (16 - 8 * c);
    }
    return out;
}

uint32_t glass_mix_layers(uint32_t under, uint32_t over, unsigned part)
{
    unsigned a = (over >> 24) * part, b = (under >> 24) * (255 - part);
    if (!(a + b))
        return 0;
    uint32_t out = (a + b) / 255 << 24;
    for (int shift = 0; shift < 24; shift += 8)
        out |= ((over >> shift & 255) * a + (under >> shift & 255) * b) / (a + b)
               << shift;
    return out;
}

void glass_draw_bar(uint8_t *layer, int stride, const struct glass_rect *at, int filled,
                    const struct glass_bar *look, const struct glass_rect *clip)
{
    int height = at->height, end = 4 * at->width;
    int radius = 8 * look->radius < 4 * height ? 8 * look->radius : 4 * height;
    filled = clip_to(filled, 0, end);
    if (filled && filled < radius)
        filled = radius; /* two corners, in quarter pixels */
    int first = clip->left > at->left ? clip->left - at->left : 0;
    int last = clip->left + clip->width - at->left;
    last = last < at->width ? last : at->width;
    for (int y = 0; y < height; y++) {
        if (at->top + y < clip->top || at->top + y >= clip->top + clip->height)
            continue;
        uint32_t *row = (uint32_t *)(layer + (at->top + y) * stride) + at->left;
        uint8_t color[3];
        for (int c = 0; c < 3; c++)
            color[c] = (uint8_t)(look->fill_top[c] +
                                 (look->fill_bottom[c] - look->fill_top[c]) * y /
                                     (height > 1 ? height - 1 : 1));
        /* The straight parts are one colour as long as nothing lies below. */
        uint32_t empty = lay(0, look->groove, look->groove[3]);
        uint32_t full = lay(empty, color, look->fill_top[3]);
        for (int x = first; x < last; x++) {
            int whole = x >= height && x < at->width - height;
            if (whole && !row[x] && 4 * x >= filled) {
                row[x] = empty;
            } else if (whole && !row[x] && 4 * (x + height) < filled) {
                row[x] = full;
            } else {
                unsigned part =
                    whole ? 16 : (unsigned)bar_part(x, y, end, height, radius);
                row[x] = lay(row[x], look->groove, look->groove[3] * part / 16);
                part = filled ? (unsigned)bar_part(x, y, filled, height, radius) : 0;
                row[x] = lay(row[x], color, look->fill_top[3] * part / 16);
            }
        }
    }
}

static inline uint32_t to_rgb565(uint32_t pixel)
{
    return (pixel >> 8 & 0xf800) | (pixel >> 5 & 0x07e0) | (pixel >> 3 & 0x001f);
}

FAST void glass_take(uint16_t *picture, int width, int height, const uint8_t *layer,
                     int stride)
{
    for (; height-- > 0; layer += stride) {
        const uint32_t *from = (const uint32_t *)layer;
        for (int x = 0; x < width; x++)
            *picture++ = (uint16_t)to_rgb565(from[x]);
    }
}

FAST void glass_put(const uint16_t *picture, int width, int height, uint8_t *layer,
                    int stride)
{
    for (; height-- > 0; layer += stride) {
        uint32_t *to = (uint32_t *)layer;
        for (int x = 0; x < width; x++) {
            uint32_t pixel = *picture++;
            if (pixel == to_rgb565(to[x]))
                continue;
            uint32_t pair = (pixel & 0xf800) << 8 | (pixel & 0x1f) << 3;
            uint32_t green = (pixel & 0x07e0) << 5;
            to[x] = 0xff000000u | pair | (pair >> 5 & 0x00070007u) | green |
                    (green >> 6 & 0x0300u);
        }
    }
}
