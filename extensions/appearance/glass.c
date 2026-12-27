/* SPDX-License-Identifier: GPL-3.0-only */

#include "glass.h"
#include <stddef.h>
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

#ifdef __arm__
/* The loops of glass_loops.S. The C code beside each one gives the same pixels. */
typedef void soften_row_fn(uint16_t *to, const uint16_t *from, int count,
                           uint32_t *buffer);
typedef void soften_columns_fn(uint32_t *to, const uint32_t *from, int to_stride,
                               int count, uint32_t *buffer, int from_stride);
soften_row_fn glass_soften_row1, glass_soften_row2, glass_soften_row3;
soften_columns_fn glass_soften_columns1, glass_soften_columns2, glass_soften_columns3;
void glass_line(uint32_t *to, const struct glass_cell *cell, int count, uint32_t v,
                uint32_t stays, uint32_t add_pair, uint32_t add_green, uint32_t by,
                const struct glass_cell *around);
void glass_ring(uint16_t *to, const struct glass_mix *mix, int step_count,
                const struct glass_cell *cells, int x, int y, int sign_x, int sign_y,
                int shift, const struct glass_cell *around, uint32_t high, uint32_t low,
                uint32_t tint_pair, uint32_t tint_green, uint32_t dots0, uint32_t dots1,
                uint32_t dots2, uint32_t dots3);
void glass_take_pairs(uint32_t *to, const uint32_t *from, int pairs);
void glass_copy_words(uint32_t *to, const uint32_t *from, int count);
_Static_assert(GLASS_COLUMNS * sizeof(struct glass_cell) == 704 &&
                   offsetof(struct glass_mix, stays) == 0 &&
                   offsetof(struct glass_mix, clear) == 1 &&
                   offsetof(struct glass_mix, white) == 2 &&
                   offsetof(struct glass_mix, around) == 3 &&
                   offsetof(struct glass_mix, tint) == 4 && GLASS_TALLEST + 8 <= 88 &&
                   GLASS_WIDTH + 2 * GLASS_REACH >= 2 * 88 + 10,
               "glass_loops.S has these");
#endif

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
        while (start < radius && row[start].cover < 32)
            start++;
        shape->whole[y] = (uint8_t)start;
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

/* A product of two numbers below 32768, for the multiplier's 16-bit form. */
static inline uint32_t times(uint32_t a, uint32_t b)
{
    return (uint32_t)((int32_t)(int16_t)a * (int16_t)b);
}

static inline uint32_t join(uint32_t red_blue, uint32_t green)
{
    uint32_t red = red_blue >> 16;
    return (red_blue + (red << 11) - (red << 16)) | green << 21;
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

/* A cell and the ones before and after it, 1 2 1. The three take turns. */
static inline __attribute__((always_inline)) void
blur_cell(struct glass_cell *cell, const struct glass_cell *before,
          const struct glass_cell *here, const struct glass_cell *after)
{
    cell->red_blue = before->red_blue + 2 * here->red_blue + after->red_blue;
    cell->green = before->green + 2 * here->green + after->green;
}

static inline __attribute__((always_inline)) void blur_line(struct glass_cell *cell,
                                                            int step, int count)
{
    struct glass_cell a = *cell, b = a, c;
    while (count > 3) {
        c = cell[step];
        blur_cell(cell, &a, &b, &c);
        cell += step;
        a = cell[step];
        blur_cell(cell, &b, &c, &a);
        cell += step;
        b = cell[step];
        blur_cell(cell, &c, &a, &b);
        cell += step;
        count -= 3;
    }
    for (; count > 0; count--, cell += step) {
        c = count > 1 ? cell[step] : b; /* the last one repeats */
        blur_cell(cell, &a, &b, &c);
        a = b;
        b = c;
    }
}

/* In both directions. The sums gain 4 bits, so nothing is rounded off. */
FAST static void blur_cells(struct glass_work *work, int columns, int rows)
{
    for (int row = 0; row < rows; row++)
        blur_line(work->cells[row], 1, columns);
    for (int column = 0; column < columns; column++)
        blur_line(&work->cells[0][column], GLASS_COLUMNS, rows);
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
    int16_t vivid = (int16_t)(look->vivid - 128);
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
            red += (int16_t)(red - grey) * vivid >> 7;
            blue += (int16_t)(blue - grey) * vivid >> 7;
            green += (int16_t)(green - 2 * grey) * vivid >> 7;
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
    const struct glass_cell *a = &work->cells[y >> 4][first];
    uint32_t v = (uint32_t)y & 15, *to = &work->line[first];
    around += first;
#ifdef __arm__
    glass_line(to, a, last - first + 1, v, stays, white_pair, white_green, by, around);
#else
    for (int count = last - first + 1; count-- > 0; a++) {
        uint32_t red_blue = a->red_blue, green = a->green;
        uint32_t more = a[GLASS_COLUMNS].red_blue - red_blue;
        uint32_t greener = a[GLASS_COLUMNS].green - green;
        red_blue = ((red_blue << 4) + v * more) >> 4 & PAIR;
        green = ((green << 4) + times(v, greener)) >> 4;
        red_blue = red_blue * stays + white_pair;
        green = times(green, stays) + white_green;
        if (by) {
            red_blue += around->red_blue * by;
            green += times(around++->green, by);
        }
        *to++ = join(red_blue >> 6 & PAIR, green >> 6);
    }
#endif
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
static inline __attribute__((always_inline)) void
draw_clear(uint16_t *to, const uint32_t *cell, int count, const uint32_t *pattern,
           uint32_t clear)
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

FAST static void draw_line_clear(uint16_t *to, const uint32_t *cell, int count,
                                 const uint32_t *pattern, uint32_t clear)
{
    if (clear == GLASS_CLEAR_FULL / 2) /* a shift in place of each product */
        draw_clear(to, cell, count, pattern, GLASS_CLEAR_FULL / 2);
    else
        draw_clear(to, cell, count, pattern, clear);
}

/* `count` pixels of a round end from (x, y) of the pane on, as if it covered them whole.
 * `edge` goes by `step`: 1 at the left end, -1 at the right one. `low` of 8 is the part
 * of the lower colours. */
FAST static void color_ring(uint16_t *to, int count, const struct glass_work *work,
                            int x, int y, const struct glass_edge *edge, int step,
                            int below, uint32_t low, const uint32_t *pattern,
                            unsigned phase, const struct glass_shape *shape)
{
    x = 4 * x + 4 * GLASS_AROUND * GLASS_CELL - 6;
    y = 4 * y + 4 * GLASS_AROUND * GLASS_CELL - 6;
#ifdef __arm__
    unsigned turn = phase - ((uintptr_t)to >> 1);
    glass_ring(to, &edge->mix[below], step * (int)sizeof *edge * 65536 + count,
               work->cells[0], x, y, -step, below ? 1 : -1,
               (int)offsetof(struct glass_edge, shift_x) -
                   (int)offsetof(struct glass_edge, mix) -
                   below * (int)sizeof(struct glass_mix),
               work->around[0], 8 - low, low, shape->tint_pair, shape->tint_green,
               pattern[turn & 3], pattern[(turn + 1) & 3], pattern[(turn + 2) & 3],
               pattern[(turn + 3) & 3]);
#else
    uint32_t high = 8 - low; /* of the two colours */
    uint32_t tint_pair = shape->tint_pair, tint_green = shape->tint_green;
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
        uint32_t color = join(red_blue, green) + apart(*to) * mix->clear;
        *to = finish(color, pattern[phase++ & 3]);
    }
#endif
}

/* The same with what is outside where the outline cuts a pixel, in the `cut` outer ones. */
FAST static void draw_ring(uint16_t *to, int count, const struct glass_work *work,
                           int x, int y, const struct glass_edge *edge, int step,
                           int cut, int below, uint32_t low, const uint32_t *pattern,
                           unsigned phase, const struct glass_shape *shape)
{
    uint16_t was[GLASS_RADIUS_MAX + 1];
    int first = step > 0 ? 0 : count - cut;
    for (int i = 0; i < cut; i++)
        was[i] = to[first + i];
    color_ring(to, count, work, x, y, edge, step, below, low, pattern, phase, shape);
    for (int i = 0; i < cut; i++) {
        uint32_t cover = edge[step * (first + i)].cover;
        to[first + i] =
            finish(apart(to[first + i]) * cover + apart(was[i]) * (32 - cover),
                   pattern[(phase + (unsigned)(first + i)) & 3]);
    }
}

/* How many of 32 parts of pixel `x` a shadow of `dark` of 256 takes. The pattern also
 * hides the steps between two parts. */
static inline uint32_t dark_part(uint32_t dark, int x, const uint32_t *pattern)
{
    return (dark + (pattern[(x + 1) & 3] >> 2 & 7)) >> 3;
}

/* Darkens the pixels from `x` to `end` of a row. Without a part to take, a pixel is as
 * it was. */
FAST static void darken(uint16_t *row, int x, int end, int width, uint32_t dark,
                        const uint32_t *pattern)
{
    x = x < 0 ? 0 : x;
    end = end < width ? end : width;
    for (int last = x + 4; x < last; x++) {
        uint32_t stays = 32 - dark_part(dark, x, pattern), dots = pattern[x & 3];
        for (int i = x; stays < 32 && i < end; i += 4)
            row[i] = finish(apart(row[i]) * stays, dots);
    }
}

/* The same at both ends of a row, from `left` and `right` inwards. */
FAST static void darken_ends(uint16_t *row, int left, int right, int count, int width,
                             const uint8_t *parts, const uint32_t *pattern)
{
    for (; count-- > 0; left++, right--) {
        uint32_t dark = *parts++, part;
        if (!dark)
            continue;
        if ((unsigned)left < (unsigned)width &&
            (part = dark_part(dark, left, pattern)) != 0)
            row[left] = finish(apart(row[left]) * (32 - part), pattern[left & 3]);
        if ((unsigned)right < (unsigned)width &&
            (part = dark_part(dark, right, pattern)) != 0)
            row[right] = finish(apart(row[right]) * (32 - part), pattern[right & 3]);
    }
}

/* The first pixel that the pane covers whole, in the row `y` from its edge. */
static int first_whole(const struct glass_shape *shape, int y)
{
    return shape->whole[y < shape->radius ? y : shape->radius];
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
#ifdef __arm__
    soften_row_fn *row;
    soften_columns_fn *columns;
#endif
};
#ifdef __arm__
#define LOOPS(n) , glass_soften_row##n, glass_soften_columns##n
#else
#define LOOPS(n)
#endif
static const struct blur blurs[GLASS_SOFTEST] = {
    {4, 2, 2, 3 LOOPS(1)}, {4, 4, 3, 4 LOOPS(2)}, {8, 4, 5, 5 LOOPS(3)}};

#ifndef __arm__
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

#else
/* The first row of a column that is softened, `none` outside the pane or the picture. */
static int first_soft(const struct glass_rect *at, const struct glass_shape *shape,
                      int x, int width, int none)
{
    int in = x - at->left, across = at->width - 1 - in;
    in = in < across ? in : across;
    if (in < 0 || x < 0 || x >= width)
        return none;
    int y = first_whole(shape, in); /* a corner is the same across and down */
    return y > SOFT_INSET ? y : SOFT_INSET;
}

/* Two columns at a time. Their first rows can differ: what only one of them has to
 * change is put back in the other. */
static void soften_pair(uint16_t *picture, int width, int height, int stride,
                        const struct glass_rect *at, const struct glass_shape *shape,
                        const struct blur *blur, struct glass_work *work, int x)
{
    int none = at->height, reach = blur->reach, tops[2];
    if (x >= at->left + shape->radius && x + 1 < at->left + at->width - shape->radius &&
        x >= 0 && x + 1 < width) {
        tops[0] = tops[1] = SOFT_INSET;
    } else {
        tops[0] = first_soft(at, shape, x, width, none);
        tops[1] = first_soft(at, shape, x + 1, width, none);
    }
    int top = tops[0] < tops[1] ? tops[0] : tops[1], count = at->height - 2 * top;
    if (count <= 0)
        return;
    uint16_t *first = picture + (at->top + top) * stride + x;
    int other = tops[0] < tops[1], apart = tops[0] != tops[1];
    int rows = tops[other] - top < count ? tops[other] - top : count;
    for (int y = 0; apart && y < rows; y++) {
        work->kept[y] = first[y * stride + other];
        work->kept[count - 1 - y] = first[(count - 1 - y) * stride + other];
    }
    const uint32_t *from = (const uint32_t *)(first - reach * stride);
    int from_stride = 2 * stride, begin = at->top + top - reach;
    if (begin < 0 || begin + count + 2 * reach > height) {
        for (int y = 0; y < count + 2 * reach; y++)
            work->column[y] =
                *(const uint32_t *)(picture +
                                    clip_to(begin + y, 0, height - 1) * stride + x);
        from = work->column;
        from_stride = sizeof *work->column;
    }
    blur->columns((uint32_t *)first, from, 2 * stride, count, work->buffer,
                  from_stride);
    for (int y = 0; apart && y < rows; y++) {
        first[y * stride + other] = work->kept[y];
        first[(count - 1 - y) * stride + other] = work->kept[count - 1 - y];
    }
}

#endif

static void soften(uint16_t *picture, int width, int height, int stride,
                   const struct glass_rect *at, const struct glass_shape *shape,
                   struct glass_work *work)
{
    const struct blur *blur = &blurs[shape->soft - 1];
    for (int y = SOFT_INSET; y < at->height - SOFT_INSET; y++) {
        int ey = at->height - 1 - y < y ? at->height - 1 - y : y;
        int inset = first_whole(shape, ey);
        int from = clip_to(at->left + inset, 0, width);
        int end = clip_to(at->left + at->width - inset, 0, width);
        uint16_t *row = picture + (at->top + y) * stride;
#ifdef __arm__
        int reach = blur->reach, count = end - from;
        const uint16_t *in = row + from - reach;
        if (count <= 0)
            continue;
        if (from < reach || end + reach > width) {
            for (int x = 0; x < count + 2 * reach; x++)
                work->row[x] = row[clip_to(from - reach + x, 0, width - 1)];
            in = work->row;
        }
        blur->row(row + from, in, count, work->buffer);
#else
        soften_row(row, from, end, width, blur);
#endif
    }
#ifdef __arm__
    int end = at->left + at->width < width ? at->left + at->width : width;
    for (int x = at->left < 0 ? 0 : at->left & ~1; x < end; x += 2)
        soften_pair(picture, width, height, stride, at, shape, blur, work, x);
#else
    soften_columns(picture, width, height, stride, at, shape, blur, work);
#endif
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
        darken_ends(row, left, right, ends, width, parts, pattern);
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
        int start = shape->start[ey], cut = shape->whole[ey] - start;
        draw_ring(row + start, from - start, work, start, y, &edges[start], 1, cut,
                  below, (uint32_t)low, dots, (unsigned)(at->left + start), shape);
        draw_ring(row + to, at->width - start - to, work, to, y,
                  &edges[at->width - 1 - to], -1, cut, below, (uint32_t)low, dots,
                  (unsigned)(at->left + to), shape);
        if (!whole)
            memcpy(shown, row + seen, bytes);
    }
}

FAST int glass_same(const uint8_t *layer, int stride, const uint32_t *copy, int width,
                    int height)
{
    for (; height-- > 0; layer += stride) {
        const uint32_t *row = (const uint32_t *)layer;
        uint32_t other = 0;
        int left = width;
        for (; left >= 4; left -= 4, row += 4, copy += 4)
            other |= (row[0] ^ copy[0]) | (row[1] ^ copy[1]) | (row[2] ^ copy[2]) |
                     (row[3] ^ copy[3]);
        for (; left > 0; left--)
            other |= *row++ ^ *copy++;
        if (other)
            return 0;
    }
    return 1;
}

void glass_copy(uint8_t *to, int to_stride, const uint8_t *from, int from_stride,
                int width, int height)
{
    for (; height-- > 0; to += to_stride, from += from_stride)
#ifdef __arm__
        glass_copy_words((uint32_t *)to, (const uint32_t *)from, width);
#else
        memcpy(to, from, (size_t)width * 4);
#endif
}

struct glass_rect glass_changes(const struct glass_rect *at,
                                const struct glass_look *look, int width, int height)
{
    int soft = look->shadow ? GLASS_SOFT : 0, down = look->shadow ? GLASS_DOWN : 0;
    int left = clip_to(at->left - soft, 0, width);
    int top = clip_to(at->top - soft, 0, height);
    int right = clip_to(at->left + at->width + soft, 0, width);
    int bottom = clip_to(at->top + at->height + soft + down, 0, height);
    return (struct glass_rect){(int16_t)left, (int16_t)top, (int16_t)(right - left),
                               (int16_t)(bottom - top)};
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
    int inside = 0, end = 2 * length, tall = 8 * height;
    if (8 * x + 7 < end && ((8 * x + 1 >= radius && 8 * x + 7 <= end - radius) ||
                            (8 * y + 1 >= radius && 8 * y + 7 <= tall - radius)))
        return 16; /* between the corners */
    for (int i = 0; i < 16; i++) {
        int px = 8 * x + 2 * (i & 3) + 1, py = 8 * y + 2 * (i >> 2) + 1;
        int dx = past(px, end, radius), dy = past(py, tall, radius);
        inside += px < end && dx * dx + dy * dy <= radius * radius;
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

FAST void glass_take(uint16_t *picture, int across, int width, int height,
                     const uint8_t *layer, int stride)
{
    for (; height-- > 0; layer += stride, picture += across) {
        const uint32_t *from = (const uint32_t *)layer;
        uint32_t *to = (uint32_t *)picture;
        int left = width;
#ifdef __arm__
        if (left >= 2) {
            glass_take_pairs(to, from, left >> 1);
            to += left >> 1;
            from += left & ~1;
            left &= 1;
        }
#endif
        for (; left >= 2; left -= 2) {
            uint32_t a = *from++, b = *from++;
            *to++ = to_rgb565(a) | (b << 8 & 0xf8000000u) | (b << 11 & 0x07e00000u) |
                    (b << 13 & 0x001f0000u);
        }
        if (left)
            *(uint16_t *)to = (uint16_t)to_rgb565(*from);
    }
}

FAST void glass_put(const uint16_t *picture, int across, int width, int height,
                    uint8_t *layer, int stride)
{
    for (; height-- > 0; layer += stride, picture += across) {
        uint32_t *to = (uint32_t *)layer;
        for (int x = 0; x < width; x++) {
            uint32_t pixel = picture[x], was = to[x];
            uint32_t color =
                (pixel & 0xf800) << 8 | (pixel & 0x07e0) << 5 | (pixel & 0x1f) << 3;
            if (!((color ^ was) & 0x00f8fcf8u))
                continue;
            to[x] = 0xff000000u | color | (color >> 5 & 0x00070007u) |
                    (color >> 6 & 0x0300u);
        }
    }
}
