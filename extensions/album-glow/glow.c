/* SPDX-License-Identifier: GPL-3.0-only */

/* The colour of the glow, and the glow itself. The colour is that of the strongest
 * group of neighbouring hues on the cover. The average of a whole cover is often a
 * brown that is nowhere on it.
 *
 * Based on RevisionOS Ambient Art by 0xAu (github.com/aurelian-th/ipod-things). */

#include "glow.h"

#define FAST __attribute__((optimize("O2"))) /* runs in each frame */

enum {
    GRID = 16,        /* samples along each side of a cover */
    HUES = 24,        /* groups of 15 degrees */
    COLORFUL = 24,    /* the least difference of the channels that has a hue */
    ENOUGH = 2500,    /* the least weight of a hue, of all samples */
    DARK_PEAK = 168,  /* the strongest channel on a dark background */
    DARK_LUMA = 92,   /* keeps white text readable */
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

void glow_pick(const uint16_t *cover, int width, int height, int stride, uint8_t rgb[3])
{
    struct {
        uint32_t weight, sum[3];
    } hues[HUES] = {0};

    int grey = 0;
    for (int i = 0; i < GRID * GRID; i++) {
        int x = (2 * (i % GRID) + 1) * width / (2 * GRID);
        int y = (2 * (i / GRID) + 1) * height / (2 * GRID);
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
    if (best < ENOUGH) {
        rgb[0] = rgb[1] = rgb[2] = (uint8_t)(grey / (GRID * GRID));
        return;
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

void glow_make_shape(struct glow_shape *shape, const struct glow_light *light)
{
    shape->most = 0;
    int from = GLOW_CELLS, to = 0, top = GLOW_HEIGHT, bottom = 0;
    for (int i = 0; i < GLOW_CELLS; i++) {
        int x = i * GLOW_CELL + GLOW_CELL / 2;
        int away = x < light->left ? light->left - x : x - light->right;
        shape->across[i] = (uint8_t)(falloff(away, light->side) * light->full / 255);
        if (!shape->across[i])
            continue;
        if (shape->across[i] > shape->most)
            shape->most = shape->across[i];
        from = i < from ? i : from;
        to = i + 1;
    }
    for (int y = 0; y < GLOW_HEIGHT; y++) {
        int strength = y < light->top ? falloff(light->top - y, light->above)
                                      : falloff(y - light->bottom, light->below);
        shape->down[y] = (uint8_t)strength;
        if (!strength)
            continue;
        top = y < top ? y : top;
        bottom = y + 1;
    }
    /* glow_paint takes two cells of two rows at a time. */
    shape->from = (uint8_t)(from & ~1);
    shape->to = (uint8_t)((to + 1) & ~1);
    shape->top = (uint8_t)(top & ~1);
    shape->bottom = (uint8_t)((bottom + 1) & ~1);
}

/* A channel at each strength, as the bits a pixel keeps and a fraction below them. */
enum { FRACTION = 16 };

static int32_t fixed(int value, int full)
{
    return value * full * 257 + value * full / 255; /* value / 255 * full */
}

/* Without the spread of the lost bits over 4 by 4 pixels the glow has rings. */
FAST void glow_make_ramp(struct glow_ramp *ramp, uint16_t background,
                         const uint8_t peak[3], int levels)
{
    static const uint8_t order[4][GLOW_CELL] = {
        {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    int behind[3];
    unpack(background, behind);
    int32_t red = fixed(behind[0], 31), red_step = fixed(peak[0], 31) - red;
    int32_t green = fixed(behind[1], 63), green_step = fixed(peak[1], 63) - green;
    int32_t blue = fixed(behind[2], 31), blue_step = fixed(peak[2], 31) - blue;
    red_step /= GLOW_LEVELS - 1;
    green_step /= GLOW_LEVELS - 1;
    blue_step /= GLOW_LEVELS - 1;
    for (int level = 0; level < levels; level++) {
        for (int y = 0; y < 4; y++) {
            uint16_t *to = ramp->pixels[y / 2][level][y & 1];
            for (int x = 0; x < GLOW_CELL; x++) {
                int32_t part =
                    level ? order[y][x] << (FRACTION - 4) : 1 << (FRACTION - 1);
                to[x] = (uint16_t)((red + part) >> FRACTION << 11 |
                                   (green + part) >> FRACTION << 5 |
                                   (blue + part) >> FRACTION);
            }
        }
        red += red_step;
        green += green_step;
        blue += blue_step;
    }
}

/* The table keeps a little away from the ends of a channel: the firmware rounds, and
 * `part` is not exact. */
FAST void glow_make_share(struct glow_share *share, uint16_t background,
                          const uint8_t peak[3], int part, int levels)
{
    static const uint8_t full[3] = {31, 63, 31}, shift[3] = {11, 5, 0};
    int behind[3];
    unpack(background, behind);
    for (int i = 0; i < levels; i++)
        share->pair[i][0] = share->pair[i][1] = 0;
    for (int c = 0; c < 3; c++) {
        int32_t from = fixed(behind[c], full[c]), to = fixed(peak[c], full[c]);
        int down = to < from;
        int32_t room = (down ? from : (full[c] << FRACTION) - from) / GLOW_PARTS * part;
        int32_t most = room - (3 << (FRACTION - 1)) - (down ? from : to) / 16;
        int32_t step =
            (down ? from - to : to - from) / GLOW_PARTS * part / (GLOW_SHARES - 1);
        int32_t value = 0;
        if (most < 0)
            most = 0;
        for (int i = 1; i < levels; i++) {
            value += step;
            if (value > most)
                value = most;
            uint32_t a = (uint32_t)(value + (1 << (FRACTION - 2))) >> FRACTION
                                                                          << shift[c];
            uint32_t b = (uint32_t)(value + (3 << (FRACTION - 2))) >> FRACTION
                                                                          << shift[c];
            uint32_t ab = a + (b << 16), ba = b + (a << 16);
            share->pair[i][0] += down ? 0 - ab : ab;
            share->pair[i][1] += down ? 0 - ba : ba;
        }
    }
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

/* Two rows from `to` on, two cells at a time. `ramp` has two rows for each strength. */
FAST static void paint_rows(word *to, const uint8_t *across, const uint8_t *end,
                            uint32_t down, const word *ramp)
{
    word *below = to + GLOW_WIDTH / 2;
#ifdef __arm__
    __asm__ volatile("1: ldrb r3, [%[across]], #1\n"
                     "ldrb r5, [%[across]], #1\n"
                     "smulbb r3, r3, %[down]\n"
                     "smulbb r5, r5, %[down]\n"
                     "lsr r3, r3, #10\n"
                     "lsr r5, r5, #10\n"
                     "add r3, %[ramp], r3, lsl #4\n"
                     "add r5, %[ramp], r5, lsl #4\n"
                     "ldm r3, {r3, r4, r8, r9}\n"
                     "ldm r5, {r5, r6, r10, r12}\n"
                     "stm %[to]!, {r3, r4, r5, r6}\n"
                     "stm %[below]!, {r8, r9, r10, r12}\n"
                     "cmp %[across], %[end]\n"
                     "bcc 1b"
                     : [to] "+&r"(to), [below] "+&r"(below), [across] "+&r"(across)
                     : [end] "r"(end), [down] "r"(down), [ramp] "r"(ramp)
                     : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "cc",
                       "memory");
#else
    for (; across < end; across++, to += 2, below += 2) {
        const word *from = ramp + (*across * down >> 10) * 4;
        to[0] = from[0];
        to[1] = from[1];
        below[0] = from[2];
        below[1] = from[3];
    }
#endif
}

void glow_paint(uint16_t *picture, const struct glow_shape *shape,
                const struct glow_ramp *ramp)
{
    if (shape->from >= shape->to)
        return;
    for (int y = shape->top; y < shape->bottom; y += 2)
        paint_rows((word *)(picture + y * GLOW_WIDTH + shape->from * GLOW_CELL),
                   shape->across + shape->from, shape->across + shape->to,
                   shape->down[y], (const word *)ramp->pixels[y >> 1 & 1]);
}
