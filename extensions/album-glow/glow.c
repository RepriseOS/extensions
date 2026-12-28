/* SPDX-License-Identifier: GPL-3.0-only */

/* The colours of the glow, and the glow itself. The colour of a part of a cover is that
 * of the strongest group of neighbouring hues in it. The average of a whole cover is
 * often a brown that is nowhere on it.
 *
 * Based on RevisionOS Ambient Art by 0xAu (github.com/aurelian-th/ipod-things). */

#include "glow.h"

#define FAST __attribute__((optimize("O2"))) /* runs in each frame */

enum {
    GRID_BITS = 4,    /* 16 samples along each side of a cover */
    HUES = 24,        /* groups of 15 degrees */
    COLORFUL = 24,    /* the least difference of the channels that has a hue */
    ENOUGH = 2500,    /* the least weight of a hue, of 256 samples */
    ZONE_BITS = 3,    /* 8 samples along each side of a zone */
    ZONE_FULL = 6000, /* the weight at which a zone has only its own colour */
    DARK_PEAK = 168,  /* the strongest channel on a dark background */
    DARK_LUMA = 92,   /* keeps white text readable */
    LOW = 40,         /* the glow leaves a channel of the background below this */
    TINT_LEAST = 150, /* the range of the strongest channel of a tint's colour */
    TINT_MOST = 210,
};

static int luma(int red, int green, int blue)
{
    return (54 * red + 183 * green + 19 * blue) >> 8;
}

static void unpack(uint16_t pixel, int rgb[3])
{
    int red = pixel >> 11, green = pixel >> 5 & 63, blue = pixel & 31;
    rgb[0] = red << 3 | red >> 2;
    rgb[1] = green << 2 | green >> 4;
    rgb[2] = blue << 3 | blue >> 2;
}

static int largest(const int rgb[3])
{
    int most = rgb[0] > rgb[1] ? rgb[0] : rgb[1];
    return most > rgb[2] ? most : rgb[2];
}

static int smallest(const int rgb[3])
{
    int least = rgb[0] < rgb[1] ? rgb[0] : rgb[1];
    return least < rgb[2] ? least : rgb[2];
}

/* 0 to HUES - 1; `range` is the difference of the largest and smallest channel. */
static int hue_group(const int rgb[3], int range)
{
    int most = largest(rgb), sixth = HUES / 6, at;
    if (most == rgb[0])
        at = (rgb[1] - rgb[2]) * sixth / range;
    else if (most == rgb[1])
        at = 2 * sixth + (rgb[2] - rgb[0]) * sixth / range;
    else
        at = 4 * sixth + (rgb[0] - rgb[1]) * sixth / range;
    return at < 0 ? at + HUES : at;
}

/* The main colour of a part of a cover. Returns the weight of its hues, or 0 for a
 * grey. `bright` is the average brightness. */
static uint32_t pick(const uint16_t *cover, int width, int height, int stride, int bits,
                     uint8_t rgb[3], int *bright)
{
    struct {
        uint32_t weight, sum[3];
    } hues[HUES] = {0};

    int grey = 0;
    for (int i = 0; i < 1 << 2 * bits; i++) {
        int x = (2 * (i & ((1 << bits) - 1)) + 1) * width >> (bits + 1);
        int y = (2 * (i >> bits) + 1) * height >> (bits + 1);
        int color[3];
        unpack(cover[y * stride + x], color);
        grey += luma(color[0], color[1], color[2]);
        int range = largest(color) - smallest(color);
        if (range < COLORFUL)
            continue;
        uint32_t weight = (uint32_t)(range * range) >> 6;
        int hue = hue_group(color, range);
        hues[hue].weight += weight;
        for (int c = 0; c < 3; c++)
            hues[hue].sum[c] += weight * (uint32_t)color[c];
    }
    *bright = grey >> 2 * bits;
    uint32_t best = 0;
    int middle = 0;
    for (int i = 0; i < HUES; i++) {
        uint32_t weight = hues[(i + HUES - 1) % HUES].weight + 2 * hues[i].weight +
                          hues[(i + 1) % HUES].weight;
        if (weight > best) {
            best = weight;
            middle = i;
        }
    }
    best <<= 8 - 2 * bits;
    if (best < ENOUGH) {
        rgb[0] = rgb[1] = rgb[2] = (uint8_t)*bright;
        return 0;
    }
    uint32_t weight = 0, sum[3] = {0};
    for (int i = HUES - 1; i <= HUES + 1; i++) {
        int hue = (middle + i) % HUES;
        weight += hues[hue].weight;
        for (int c = 0; c < 3; c++)
            sum[c] += hues[hue].sum[c];
    }
    for (int c = 0; c < 3; c++)
        rgb[c] = (uint8_t)(sum[c] / weight);
    return best;
}

/* A pale colour gets more of its hue. The strongest channel stays. */
static void enrich(uint8_t rgb[3])
{
    int color[3] = {rgb[0], rgb[1], rgb[2]};
    int most = largest(color), range = most - smallest(color);
    if (range < COLORFUL / 2 || 2 * range >= most)
        return;
    int wanted = 4 * range < most ? 2 * range : most / 2;
    for (int c = 0; c < 3; c++)
        rgb[c] = (uint8_t)(most - (most - color[c]) * wanted / range);
}

/* Light that is about as bright as the edge it comes from hides the edge. It has to be
 * a lot brighter. Else it gets darker than the edge, a pale colour more than a rich
 * one. */
static void set_apart(uint8_t rgb[3], int edge)
{
    int color[3] = {rgb[0], rgb[1], rgb[2]};
    int most = largest(color), bright = luma(color[0], color[1], color[2]);
    if (edge * 8 < bright * 5)
        return;
    int part = most ? (most - smallest(color)) * 256 / most : 0;
    part = part < 128 ? 128 : part > 192 ? 192 : part;
    part = bright ? part * edge / bright : 256;
    part = part < 108 ? 108 : part > 256 ? 256 : part;
    for (int c = 0; c < 3; c++)
        rgb[c] = (uint8_t)(color[c] * part >> 8);
}

/* A zone goes a third into the cover. One with little colour takes the main one. */
void glow_pick(const uint16_t *cover, int width, int height, int stride,
               struct glow_colors *colors)
{
    uint8_t peak[3];
    int bright;
    pick(cover, width, height, stride, GRID_BITS, colors->main, &bright);
    glow_peak(colors->main, peak);
    for (int edge = 0; edge < GLOW_EDGES; edge++)
        for (int i = 0; i < GLOW_ZONES; i++) {
            int upright = edge >= GLOW_LEFT, x = 0, y = 0, w = width / 3,
                h = height / 3;
            if (upright) {
                x = edge == GLOW_RIGHT ? width - w : 0;
                y = i * height / GLOW_ZONES;
                h = height / GLOW_ZONES;
            } else {
                y = edge == GLOW_BOTTOM ? height - h : 0;
                x = i * width / GLOW_ZONES;
                w = width / GLOW_ZONES;
            }
            uint8_t rgb[3], *to = colors->edge[edge][i];
            uint32_t own =
                pick(cover + y * stride + x, w, h, stride, ZONE_BITS, rgb, &bright);
            own = own > ZONE_FULL ? 256 : own * 256 / ZONE_FULL;
            enrich(rgb);
            glow_peak(rgb, to);
            for (int c = 0; c < 3; c++)
                to[c] = (uint8_t)(peak[c] + ((to[c] - peak[c]) * (int)own >> 8));
            set_apart(to, bright);
        }
}

int glow_is_dark(uint16_t background)
{
    int rgb[3];
    unpack(background, rgb);
    return luma(rgb[0], rgb[1], rgb[2]) < 128;
}

/* A colour keeps its hue at any brightness. A grey keeps its brightness too, so that
 * a black cover glows less than a white one. */
void glow_peak(const uint8_t rgb[3], uint8_t peak[3])
{
    int color[3] = {rgb[0], rgb[1], rgb[2]};
    int most = largest(color), range = most - smallest(color);
    int wanted = range < COLORFUL / 2 ? 44 + most * 3 / 16 : DARK_PEAK;
    if (!most)
        color[0] = color[1] = color[2] = most = 1;
    for (int c = 0; c < 3; c++)
        color[c] = color[c] * wanted / most;
    int bright = luma(color[0], color[1], color[2]);
    for (int c = 0; c < 3; c++) {
        if (bright > DARK_LUMA)
            color[c] = color[c] * DARK_LUMA / bright;
        peak[c] = (uint8_t)color[c];
    }
}

/* A quarter of the colour is its grey, so that the tint is soft. Green takes the steps
 * of red and blue, as its finer ones give a grey a green cast. */
void glow_tint(const uint8_t rgb[3], uint16_t background, int part, uint8_t tint[3])
{
    int color[3] = {rgb[0], rgb[1], rgb[2]}, behind[3];
    unpack(background & ~(1 << 5), behind);
    behind[1] = behind[1] >> 3 << 3 | behind[1] >> 5;
    int most = largest(color);
    int wanted = most < TINT_LEAST ? TINT_LEAST : most > TINT_MOST ? TINT_MOST : most;
    if (!most)
        color[0] = color[1] = color[2] = most = 1;
    for (int c = 0; c < 3; c++)
        color[c] = color[c] * wanted / most;
    int grey = luma(color[0], color[1], color[2]);
    for (int c = 0; c < 3; c++) {
        int soft = (color[c] * 3 + grey) / 4;
        int value = (behind[c] * (256 - part) + soft * part + 128) >> 8;
        int step = (value * 31 + 127) / 255;
        tint[c] = (uint8_t)(step << 3 | step >> 2);
    }
}

/* Light falls off with the square of the distance: to half at a third of `reach`. The
 * second factor brings it to 0 there. */
static int falloff(int distance, int reach)
{
    if (distance <= 0)
        return 255;
    if (distance >= reach)
        return 0;
    int all = reach * reach, square = distance * distance;
    return 255 * all / (all + 9 * square) * (all - square) / all;
}

/* How much of 256 each zone from `start` to `end` gives to the place `at`. */
static void share_zones(uint16_t parts[GLOW_ZONES], int at, int start, int end,
                        int blend)
{
    int32_t weights[GLOW_ZONES], sum = 0;
    at = at < start ? start : at > end ? end : at;
    for (int i = 0; i < GLOW_ZONES; i++) {
        int away = at - start - (2 * i + 1) * (end - start) / (2 * GLOW_ZONES);
        int left = blend - (away < 0 ? -away : away);
        weights[i] = left > 0 ? left * left : 0;
        sum += weights[i];
    }
    int left = 256, most = 0;
    for (int i = 0; i < GLOW_ZONES; i++) {
        parts[i] = (uint16_t)(sum ? weights[i] * 256 / sum : 0);
        left -= parts[i];
        most = weights[i] > weights[most] ? i : most;
    }
    parts[most] = (uint16_t)(parts[most] + left);
}

static int column_x(int column)
{
    return column * GLOW_STEP + 2;
}

static int row_y(int row)
{
    return row * GLOW_STEP + 1;
}

/* 0 to 256 from `start` to `end`. */
static int between(int at, int start, int end)
{
    return at <= start ? 0 : at >= end ? 256 : (at - start) * 256 / (end - start);
}

void glow_make_shape(struct glow_shape *shape, const struct glow_light *light)
{
    for (int i = 0; i < GLOW_COLUMNS; i++) {
        int x = column_x(i);
        int away = x < light->left ? light->left - x : x - light->right;
        shape->across[i] = (uint8_t)(falloff(away, light->side) * light->full / 255);
        share_zones(shape->column_zones[i], x, light->left, light->right, light->blend);
    }
    for (int i = 0; i < GLOW_ROWS; i++) {
        int y = row_y(i);
        shape->lower[i] = (uint16_t)between(y, light->top, light->bottom);
        shape->down[i] =
            (uint8_t)(y < light->top ? falloff(light->top - y, light->above)
                                     : falloff(y - light->bottom, light->below));
        share_zones(shape->row_zones[i], y, light->top, light->bottom, light->blend);
    }
}

/* Where the channels are in a point and in a sum. A sum of eight points has five bits
 * below each step of a pixel. */
enum { BLUE_AT = 0, RED_AT = 11, GREEN_AT = 21, BELOW = 5 };

/* A point from channels of 0 to 255, in 256ths. */
static inline uint32_t point(int32_t red, int32_t green, int32_t blue)
{
    enum { HALF = 1 << 16 };

    return (uint32_t)(red * 249 + HALF) >> 17 << RED_AT |
           (uint32_t)(green * 506 + HALF) >> 17 << GREEN_AT |
           (uint32_t)(blue * 249 + HALF) >> 17;
}

/* The channels of a pixel, 0 to 255 in 256ths. */
static void unpack_exactly(uint16_t pixel, int32_t channels[3])
{
    channels[0] = (pixel >> 11) * 65280 / 31;
    channels[1] = (pixel >> 5 & 63) * 65280 / 63;
    channels[2] = (pixel & 31) * 65280 / 31;
}

uint32_t glow_sum(uint16_t color)
{
    return (uint32_t)(color >> 11) << (RED_AT + BELOW) |
           (uint32_t)(color >> 5 & 63) << (GREEN_AT + BELOW) |
           (uint32_t)(color & 31) << (BLUE_AT + BELOW);
}

/* A reflection has the background in it with an error of a step. A sum with less than
 * the background could take more from a dark channel than there is. */
static int limit(int value, int32_t behind)
{
    int least = behind < LOW << 8 ? (behind + 255) >> 8 : LOW;
    return value > least ? value : least;
}

FAST static void mix_zones(int16_t to[3], const uint16_t parts[GLOW_ZONES],
                           const uint8_t zones[GLOW_ZONES][3], const int32_t behind[3])
{
    int32_t sum[3] = {0};
    for (int i = 0; i < GLOW_ZONES; i++) {
        int32_t part = parts[i];
        if (!part)
            continue;
        sum[0] += part * zones[i][0];
        sum[1] += part * zones[i][1];
        sum[2] += part * zones[i][2];
    }
    for (int c = 0; c < 3; c++)
        to[c] = (int16_t)limit(sum[c] >> 8, behind[c]);
}

/* A square has light if one of the points around it has. */
static void set_range(struct glow_map *map, int from, int to, int top, int bottom)
{
    map->from = (uint8_t)(from ? from - 1 : 0);
    map->to = (uint8_t)(to < GLOW_COLUMNS ? to : GLOW_COLUMNS - 1);
    map->top = (uint8_t)(top ? top - 1 : 0);
    map->bottom = (uint8_t)(bottom < GLOW_ROWS ? bottom : GLOW_ROWS - 1);
}

/* Beside the cover the colour is that of the row, above and below it that of the
 * column. At a corner they mix by the distances. */
FAST void glow_make_map(struct glow_map *map, const struct glow_light *light,
                        const struct glow_shape *shape, uint16_t background,
                        const struct glow_colors *colors)
{
    int16_t above[GLOW_COLUMNS][3], under[GLOW_COLUMNS][3];
    int32_t behind[3];
    unpack_exactly(background, behind);
    uint32_t plain = glow_sum(background) >> 3;
    for (int i = 0; i < GLOW_COLUMNS; i++) {
        mix_zones(above[i], shape->column_zones[i], colors->edge[GLOW_TOP], behind);
        mix_zones(under[i], shape->column_zones[i], colors->edge[GLOW_BOTTOM], behind);
    }
    int from = GLOW_COLUMNS, to_column = 0, top = GLOW_ROWS, bottom = 0;
    for (int i = 0; i < GLOW_COLUMNS; i++)
        if (shape->across[i]) {
            from = i < from ? i : from;
            to_column = i + 1;
        }
    for (int j = 0; j < GLOW_ROWS; j++)
        if (shape->down[j]) {
            top = j < top ? j : top;
            bottom = j + 1;
        }
    set_range(map, from, to_column, top, bottom);
    for (int j = 0; j < GLOW_ROWS; j++) {
        uint32_t *to = map->points[j];
        int32_t down = shape->down[j];
        int y = row_y(j), lower = shape->lower[j];
        /* In Cover Flow only the upper and lower edges contribute. Outside
         * the cover, an entire row uses one of those edges unmixed. */
        if (!light->rows && (lower == 0 || lower == 256)) {
            const int16_t (*edge)[3] = lower ? under : above;
            for (int i = 0; i < GLOW_COLUMNS; i++) {
                int32_t strength = shape->across[i] * down >> 8;
                int32_t rest = 256 - strength;
                to[i] = strength
                            ? point((behind[0] * rest >> 8) + edge[i][0] * strength,
                                    (behind[1] * rest >> 8) + edge[i][1] * strength,
                                    (behind[2] * rest >> 8) + edge[i][2] * strength)
                            : plain;
            }
            continue;
        }
        int off = y < light->top ? light->top - y : y - light->bottom;
        int16_t left[3], right[3];
        off = off < 0 ? 0 : off * off;
        if (light->rows) {
            mix_zones(left, shape->row_zones[j], colors->edge[GLOW_LEFT], behind);
            mix_zones(right, shape->row_zones[j], colors->edge[GLOW_RIGHT], behind);
        }
        for (int i = 0; i < GLOW_COLUMNS; i++) {
            int32_t strength = shape->across[i] * down >> 8;
            if (!strength) {
                to[i] = plain;
                continue;
            }
            const int16_t *near = lower < 256 ? above[i] : under[i];
            int32_t rgb[3] = {near[0], near[1], near[2]};
            if (lower && lower < 256)
                for (int c = 0; c < 3; c++)
                    rgb[c] += (under[i][c] - rgb[c]) * lower >> 8;
            if (light->rows) {
                int x = column_x(i), later = between(x, light->left, light->right);
                int away = x < light->left ? light->left - x : x - light->right;
                away = away < 0 ? 0 : away * away;
                int beside = (away + 60) * light->rows / (away + off + 120);
                for (int c = 0; c < 3; c++) {
                    int32_t row = left[c] + ((right[c] - left[c]) * later >> 8);
                    rgb[c] += (row - rgb[c]) * beside >> 8;
                }
            }
            int32_t rest = 256 - strength;
            to[i] = point((behind[0] * rest >> 8) + rgb[0] * strength,
                          (behind[1] * rest >> 8) + rgb[1] * strength,
                          (behind[2] * rest >> 8) + rgb[2] * strength);
        }
    }
}

void glow_make_even_map(struct glow_map *map, uint16_t background, const uint8_t rgb[3])
{
    int32_t behind[3];
    unpack_exactly(background, behind);
    uint32_t all = point(limit(rgb[0], behind[0]) << 8, limit(rgb[1], behind[1]) << 8,
                         limit(rgb[2], behind[2]) << 8);
    for (int j = 0; j < GLOW_ROWS; j++)
        for (int i = 0; i < GLOW_COLUMNS; i++)
            map->points[j][i] = all;
}

typedef uint32_t __attribute__((may_alias)) word;

FAST void glow_fill(uint16_t *picture, const uint8_t rgb[3])
{
    uint32_t pixel = (uint32_t)(rgb[0] >> 3 << 11 | rgb[1] >> 2 << 5 | rgb[2] >> 3);
    word two = pixel | pixel << 16;
    word *end = (word *)(picture + GLOW_WIDTH * GLOW_HEIGHT);
    word *to = (word *)picture;
#ifdef __arm__
    __asm__ volatile("mov r3, %[two]\n"
                     "mov r4, r3\n"
                     "mov r5, r3\n"
                     "mov r6, r3\n"
                     "mov r8, r3\n"
                     "mov r9, r3\n"
                     "mov r10, r3\n"
                     "mov r12, r3\n"
                     "1: stm %[to]!, {r3, r4, r5, r6, r8, r9, r10, r12}\n"
                     "stm %[to]!, {r3, r4, r5, r6, r8, r9, r10, r12}\n"
                     "cmp %[to], %[end]\n"
                     "bcc 1b"
                     : [to] "+&r"(to)
                     : [two] "r"(two), [end] "r"(end)
                     : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "cc",
                       "memory");
#else
    while (to < end)
        *to++ = two;
#endif
}

/* Two pixels repeat along a row. Without the spread of the lost bits over 2 by 4 pixels
 * the glow has rings. These are the parts of 32 that are added before the bits are cut
 * off:   first row 2, 18   second row 26, 10   third row 6, 22   fourth row 30, 14 */
#define EACH(red_blue, green)                                                          \
    ((red_blue) * (1u << BLUE_AT | 1u << RED_AT) + (green) * (1u << GREEN_AT))

/* The first sum gives red and blue of the first pixel and green of the second one, which
 * are in place then. The second sum gives the rest with its halves swapped. */
#define TWO_PIXELS(first, second)                                                      \
    (((first) >> BELOW & CHANNELS) | half_turn((second) >> BELOW & CHANNELS))

static inline uint32_t half_turn(uint32_t value)
{
    return value >> 16 | value << 16;
}

/* Two rows, `part` of four from the upper points to the lower ones. `half` is half of
 * what the first sum gets. */
FAST static inline __attribute__((always_inline)) void
paint_rows(word *to, const uint32_t *upper, const uint32_t *end, uint32_t part,
           uint32_t half)
{
    enum { CHANNELS = 0x07e0f81f };

    const uint32_t other = EACH(16, 0) - EACH(0, 16), below = EACH(8, 8);
    uint32_t at = upper[0] * (4 - part) + upper[GLOW_COLUMNS] * part + half;
#ifdef __arm__
/* The two words that repeat in a row and in the one below it. */
#define TWO_ROWS(place, below_place)                                                   \
    "and r5, %[channels], r4, lsr #5\n"                                                \
    "add r4, r4, %[other]\n"                                                           \
    "and r6, %[channels], r4, lsr #5\n"                                                \
    "orr r5, r5, r6, ror #16\n"                                                        \
    "str r5, [%[to], #" #place "]\n"                                                   \
    "str r5, [%[to], #" #place " + 4]\n"                                               \
    "add r4, r4, %[below]\n"                                                           \
    "and r5, %[channels], r4, lsr #5\n"                                                \
    "sub r4, r4, %[other]\n"                                                           \
    "and r6, %[channels], r4, lsr #5\n"                                                \
    "orr r5, r5, r6, ror #16\n"                                                        \
    "str r5, [%[to], #" #below_place "]\n"                                             \
    "str r5, [%[to], #" #below_place " + 4]\n"
    __asm__ volatile(
        "1: ldr r4, [%[upper], #4]!\n"
        "ldr r5, [%[upper], #164]\n"
        "sub r5, r5, r4\n"
        "mla r6, r5, %[part], %[half]\n"
        "add r3, r6, r4, lsl #2\n"
        "mov r4, %[at], lsl #1\n" TWO_ROWS(0, 640) "add r4, %[at], r3\n" TWO_ROWS(
            8, 648) "mov %[at], r3\n"
                    "add %[to], %[to], #16\n"
                    "cmp %[upper], %[end]\n"
                    "bcc 1b"
        : [to] "+&r"(to), [upper] "+&r"(upper), [at] "+&r"(at)
        : [end] "r"(end), [part] "r"(part), [half] "r"(half), [channels] "r"(CHANNELS),
          [other] "r"(other), [below] "r"(below)
        : "r3", "r4", "r5", "r6", "cc", "memory");
    _Static_assert(GLOW_COLUMNS * 4 == 164 && GLOW_WIDTH * 2 == 640, "");
#else
    while (upper < end) {
        upper++;
        uint32_t next = upper[0] * (4 - part) + upper[GLOW_COLUMNS] * part + half;
        for (int i = 0; i < 2; i++) {
            uint32_t first = at + (i ? next : at), second = first + other;
            to[2 * i] = to[2 * i + 1] = TWO_PIXELS(first, second);
            first = second + below;
            second = first - other;
            word *under = to + GLOW_WIDTH / 2 + 2 * i;
            under[0] = under[1] = TWO_PIXELS(first, second);
        }
        to += GLOW_STEP / 2;
        at = next;
    }
#endif
}

void glow_paint(uint16_t *picture, const struct glow_map *map)
{
    if (map->from >= map->to)
        return;
    for (int y = map->top * GLOW_STEP; y < map->bottom * GLOW_STEP; y += 2) {
        const uint32_t *points = map->points[y / GLOW_STEP];
        paint_rows((word *)(picture + y * GLOW_WIDTH + map->from * GLOW_STEP),
                   points + map->from, points + map->to, (uint32_t)y % GLOW_STEP / 2,
                   y & 2 ? EACH(3, 11) : EACH(1, 9));
    }
}

void glow_fill_squares(uint16_t *picture, uint32_t two, int column, int row, int count)
{
    word *to = (word *)(picture + (row * GLOW_WIDTH + column) * GLOW_STEP);
    for (int y = 0; y < GLOW_STEP; y++, to += (GLOW_WIDTH - count * GLOW_STEP) / 2)
        for (int i = 0; i < count; i++, to += 4)
            to[0] = two, to[1] = two, to[2] = two, to[3] = two;
}

FAST void glow_paint_squares(uint16_t *picture, const struct glow_map *map,
                             uint16_t background, int column, int row, int count)
{
    const uint32_t plain = background * 0x10001u;
    int end = column + count, from = map->from > column ? map->from : column,
        to = map->to < end ? map->to : end;
    if (from >= to || row < map->top || row >= map->bottom) {
        glow_fill_squares(picture, plain, column, row, count);
        return;
    }
    if (column < from)
        glow_fill_squares(picture, plain, column, row, from - column);
    if (to < end)
        glow_fill_squares(picture, plain, to, row, end - to);
    const uint32_t *points = map->points[row];
    uint16_t *at = picture + (row * GLOW_WIDTH + from) * GLOW_STEP;
    for (uint32_t part = 0; part < 4; part++, at += 2 * GLOW_WIDTH)
        paint_rows((word *)at, points + from, points + to, part,
                   part & 1 ? EACH(3, 11) : EACH(1, 9));
}
