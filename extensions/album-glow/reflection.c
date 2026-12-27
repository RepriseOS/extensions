/* SPDX-License-Identifier: GPL-3.0-only */

/* The firmware makes the picture of a reflection once. It fades each row to the
 * plain background, so the picture covers the glow with a box. The part of the
 * background in a row is known, and each pixel gets the glow in the same part:
 * pixel + part * (glow - background). The glow is a sum of points of the map, the
 * background is kept for each part.
 *
 * The software GL draws in tiles of 8 by 8 pixels. While it draws a reflection, its
 * draw function runs behind draw_tile. */

#include "reflection.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"

#define FAST __attribute__((optimize("O2"))) /* runs in each frame */

enum { TILE = 8, STEPS = 32 };

/* 1 - (0.6 * (1 - t)) ^ 1.4 in GLOW_PARTS, by t in STEPS. */
static const uint8_t background_part[STEPS + 1] = {
    16, 17, 18, 18, 19, 20, 20, 21, 22, 22, 23, 23, 24, 24, 25, 26, 26,
    27, 27, 28, 28, 28, 29, 29, 30, 30, 30, 31, 31, 31, 32, 32, 32};

enum { LEAST_PART = 16 };

typedef void draw_fn(void *tile, int32_t *varyings, uint8_t *mask);
static draw_fn *apple_draw;
static void *drawn_tile;
static int active, in_reflection;

static const uint16_t *glow_picture;
static const struct glow_map *glow_map;
static uint16_t glow_background;
static uint32_t plain;                                   /* the sum of the background */
static uint32_t plain_part[GLOW_PARTS - LEAST_PART + 1]; /* and each part of it */

typedef uint32_t __attribute__((may_alias)) word;

static inline uint32_t half_turn(uint32_t value)
{
    return value >> 16 | value << 16;
}

/* Adds to the pixels of a row in `bits`. `turned` is `lift` for the pixels in turn. */
FAST static void add_some(uint16_t *row, uint32_t bits, uint32_t lift, uint32_t turned)
{
    for (int x = 0; bits; x += 2, bits >>= 2) {
        word *both = (word *)(row + x);
        if ((bits & 3) == 3)
            *both += lift;
        else if (bits & 1)
            row[x] = (uint16_t)(row[x] + lift);
        else if (bits & 2)
            row[x + 1] = (uint16_t)(row[x + 1] + turned);
    }
}

FAST static inline void add_row(uint16_t *row, uint32_t bits, uint32_t lift,
                                uint32_t turned)
{
    if (bits != 0xff) {
        add_some(row, bits, lift, turned);
        return;
    }
    __asm__ volatile("ldm %[row], {r3, r4, r5, r12}\n"
                     "add r3, r3, %[add]\n"
                     "add r4, r4, %[add]\n"
                     "add r5, r5, %[add]\n"
                     "add r12, r12, %[add]\n"
                     "stm %[row], {r3, r4, r5, r12}"
                     :
                     : [row] "r"(row), [add] "r"(lift)
                     : "r3", "r4", "r5", "r12", "memory");
}

/* What the pixels of a tile get added: a word to a row, for two pixels side by side. The
 * two halves swap places in every other row. Returns 0 where it is nothing. The sides of a turned cover differ by less than a
 * row within a tile. */
FAST static int find_lift(const uint16_t *color, const int32_t t[4],
                          uint32_t rows[TILE])
{
    int32_t step = t[1] + t[3], at = t[0] + t[2] + step / 2;
    uint32_t offset = (uint32_t)(color - glow_picture);
    if (!in_reflection || offset >= GLOW_WIDTH * GLOW_HEIGHT || offset % TILE)
        return 0;
    uint32_t top = offset / GLOW_WIDTH;
    const uint32_t *points =
        &glow_map->points[top / TILE][(offset - top * GLOW_WIDTH) / TILE];
    uint32_t upper = points[0] + points[1];
    uint32_t lower = points[GLOW_COLUMNS] + points[GLOW_COLUMNS + 1];
    if (upper * 4 == plain && lower * 4 == plain)
        return 0;
    uint32_t sum = upper * 4;
    for (int y = 0; y < TILE; y += 2, at += 2 * step, sum += lower - upper) {
        int32_t place = at >> 12;
        uint32_t part = background_part[place < 0 ? 0 : place > STEPS ? STEPS : place];
        /* Whole words, as no channel leaves its range. */
        uint32_t lit = glow_part(sum, part), less = plain_part[part - LEAST_PART];
        rows[y] = sum == plain ? 0 : lit - less;
        rows[y + 1] = sum == plain ? 0 : half_turn(lit) - half_turn(less);
    }
    return 1;
}

/* Draws the picture and adds the glow. */
FAST static void draw_tile(void *tile, int32_t *varyings, uint8_t *mask)
{
    uint16_t *row = RV_FIELD(tile, GLTile_color, uint16_t *);
    uint32_t lift[TILE];
    uint8_t drawn[TILE];
    /* The draw function changes both. */
    int lit = find_lift(row, &RV_FIELD(varyings, GLTileVaryings_t, int32_t), lift);
    for (int y = 0; y < TILE; y++)
        drawn[y] = mask[y];
    apple_draw(tile, varyings, mask);
    for (int y = 0; lit && y < TILE; y++, row += GLOW_WIDTH)
        add_row(row, drawn[y], lift[y], lift[y ^ 1]);
}

const struct cover_lift_service reflection_lift = {COVER_LIFT_ID, (void *)draw_tile,
                                                   find_lift};

static uint32_t begin_draw(void *tile, const void *next)
{
    uint32_t result = rv_hook_next(next, (uint32_t)tile, 0, 0, 0, 0, 0);
    if (!in_reflection)
        return result;
    drawn_tile = tile;
    apple_draw = RV_FIELD(tile, GLTile_draw_function, draw_fn *);
    RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_tile;
    return result;
}

/* The last row of a reflection is almost the plain background it was faded to. The
 * firmware does not make the picture again when the background changes. The sums above
 * are only right for the same background, so an older picture is drawn without glow. */
static int fades_to_background(const uint8_t *mesh)
{
    const uint8_t *artwork = RV_FIELD(mesh, GLQuadMesh_texture, const uint8_t *);
    uint8_t *context = eglGetCurrentContext();
    uint32_t name = artwork ? RV_FIELD(artwork, ArtworkTexture_name, uint32_t) : 0;
    if (!name || !context)
        return 0;
    const uint8_t *texture =
        GLTextureMap_GetOrCreate(context + GLContext_textures, name);
    const uint16_t *pixels = RV_FIELD(texture, GLTexture_texels, const uint16_t *);
    uint32_t width = RV_FIELD(texture, GLTexture_width_log2, uint32_t);
    uint32_t height = RV_FIELD(texture, GLTexture_height_log2, uint32_t);
    if (!pixels || width > 8 || height > 8)
        return 0;
    int last = pixels[((1 << height) - 1) << width];
    int red = (last >> 11) - (glow_background >> 11);
    int green = (last >> 5 & 63) - (glow_background >> 5 & 63);
    int blue = (last & 31) - (glow_background & 31);
    return red * red <= 1 && green * green <= 4 && blue * blue <= 1;
}

static uint32_t draw_reflection(uint32_t mesh, const void *next)
{
    in_reflection = active && fades_to_background((const uint8_t *)mesh);
    uint32_t result = rv_hook_next(next, mesh, 0, 0, 0, 0, 0);
    in_reflection = 0;
    if (drawn_tile)
        RV_FIELD(drawn_tile, GLTile_draw_function, draw_fn *) = apple_draw;
    drawn_tile = 0;
    return result;
}

void reflection_begin(const uint16_t *picture, const struct glow_map *map,
                      uint16_t background)
{
    glow_picture = picture;
    glow_map = map;
    static int ready;
    if (ready && glow_background == background) {
        active = 1;
        return;
    }
    ready = 1;
    glow_background = background;
    plain = glow_sum(background);
    for (uint32_t i = 0; i <= GLOW_PARTS - LEAST_PART; i++)
        plain_part[i] = glow_part(plain, i + LEAST_PART);
    active = 1;
}

void reflection_end(void)
{
    active = 0;
}

/* Appearance rounds the covers with the same two calls. Its draw function has to call
 * this one, and this one has to be taken out last. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_GLContext_BeginDraw_SelectFunctions_call, begin_draw, 10),
    RV_HOOK_FILTER_AT(RV_SITE_ArtworkRenderer_Draw_Reflection_call, draw_reflection,
                      -10),
};

void reflection_follow(int wanted)
{
    static unsigned bound;
    while (wanted && bound < RV_COUNT(hooks) &&
           rv_hook_bind(self, &hooks[bound]) == RV_OK)
        bound++;
    while (bound && (!wanted || bound < RV_COUNT(hooks)))
        rv_hook_unbind(self, &hooks[--bound]);
}
