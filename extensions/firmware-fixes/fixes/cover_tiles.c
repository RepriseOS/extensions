/* SPDX-License-Identifier: GPL-3.0-only */

#pragma GCC optimize("O2")

/* Draws the covers of Cover Flow and their reflections, tile by tile. A cover stands
 * upright, so its distance, its depth and its place across the picture are the same in
 * all rows. They are worked out once for a column of tiles.
 *
 * A byte for each tile tells what the depth buffer holds. It takes the place of clearing
 * the buffer. Up to five covers can share a tile. Each has one row of depths and a mask
 * of its pixels there. The background is painted only in tiles where the covers leave
 * some of it open.
 *
 * A tile with more covers, with single depths written into it or with depths out of
 * range has a depth for each pixel. It goes through the depth test in gl_depth_test.S
 * and through the functions Appearance puts into the GL. The other tiles at a round
 * corner are cut by the functions of cover_curve.h. */

#include "cover_tiles.h"
#include "../../shared/cover_curve.h"
#include "../../shared/cover_lift.h"
#include "../fix.h"
#include "gl_texture_loops.h"
#include "osos-2.0.5.h"
#include <stddef.h>

enum {
    TILE = 8,
    WHOLE = 65536, /* the side of a picture in s and t */
    COLUMNS = TILES_ACROSS + 1,
    VARYINGS = 6, /* the colour, s and t */
};

/* GLTileCoverageInput: what GLTile_FillPolygon keeps on its stack for a row of tiles. */
struct plane {
    int32_t value, across, down, down_again;
};

struct planes {
    struct plane w, depth; /* the depth steps by a pixel */
    struct plane times_w[VARYINGS];
    int32_t unused[12];
    int32_t x, y;
};

enum { S = 4, T = 5 };

/* Hook priorities. INNERMOST runs after the filters of the other extensions, next to
 * Apple's code. AFTER_COVERS ends the frame once Cover Flow Antialiasing and Appearance,
 * from 0 on, are done with the depths. */
enum { INNERMOST = 20, AFTER_COVERS = -10 };

_Static_assert(offsetof(struct plane, across) == GLTileInputVarying_tile_step_x &&
                   offsetof(struct plane, down) == GLTileInputVarying_tile_step_y &&
                   sizeof(struct plane) == GLTileInputVarying_bytes,
               "GLTileInputVarying");
_Static_assert(
    offsetof(struct planes, w.across) == GLTileCoverageInput_inverse_w_tile_step_x &&
        offsetof(struct planes, w.down) == GLTileCoverageInput_inverse_w_tile_step_y &&
        offsetof(struct planes, depth) == GLTileCoverageInput_depth &&
        offsetof(struct planes, depth.across) == GLTileCoverageInput_depth_step_x &&
        offsetof(struct planes, depth.down) == GLTileCoverageInput_depth_step_y &&
        offsetof(struct planes, times_w) == GLTileCoverageInput_varyings &&
        offsetof(struct planes, x) == GLTileCoverageInput_x &&
        offsetof(struct planes, y) == GLTileCoverageInput_y,
    "GLTileCoverageInput");

struct row {
    uint8_t coverage[TILE];
    int32_t end, unused, whole_end, whole;
};

/* GLTileVarying: a value at both sides of a tile, each with its step down a pixel. */
struct varying {
    int32_t left, left_step, right, right_step;
};

_Static_assert(offsetof(struct varying, left_step) == GLTileVarying_left_step &&
                   offsetof(struct varying, right) == GLTileVarying_right &&
                   offsetof(struct varying, right_step) == GLTileVarying_right_step &&
                   S * sizeof(struct varying) == GLTileVaryings_s &&
                   T * sizeof(struct varying) == GLTileVaryings_t,
               "GLTileVarying");

typedef uint32_t cover_all_fn(void *tile, void *planes, uint8_t *mask);
typedef uint32_t cover_spans_fn(void *tile, void *planes, const uint16_t *spans,
                                uint8_t *mask);
typedef void draw_fn(void *tile, struct varying *varyings, uint8_t *mask);

uint32_t gl_test_depth_spans(void *tile, void *planes, const uint16_t *spans,
                             uint8_t *mask);

typedef uint32_t __attribute__((may_alias)) word;

/* The covers in a tile, in place of its depths. A pixel is in one layer at most. A
 * cover has the same depths in each row. */
struct layer {
    uint32_t near[TILE / 2]; /* the depths of a row, two in a word */
    uint32_t pixels[2];      /* a byte to a row, the leftmost pixel in bit 0 */
};

enum { LAYERS = 5 };

_Static_assert(sizeof(struct layer) == 24, "cover_masks.S");

void cover_mask_spans(const uint16_t *spans, int32_t x, uint32_t pixels[2]);
uint32_t cover_mask_visible(const uint32_t near[TILE / 2], const struct layer *layers,
                            int count, uint32_t pixels[2]);
_Static_assert(LAYERS * sizeof(struct layer) <= TILE * TILE * 2,
               "the depths of a tile");

/* A tile for the loops in cover_loops.S. They change it. */
struct cover_run {
    const uint8_t *const *columns;
    uint16_t *to;
    struct varying t;
    uint32_t down; /* from the upper texels to the lower ones, for two pixels */
    uint8_t coverage[TILE];
    uint32_t lift[TILE];
};
#ifdef __arm__
_Static_assert(offsetof(struct cover_run, down) == 24, "cover_loops.S");
_Static_assert(offsetof(struct cover_run, coverage) == 28, "cover_loops.S");
_Static_assert(offsetof(struct cover_run, lift) == 36, "cover_loops.S");
#endif

void cover_loop_nearest(struct cover_run *run);
void cover_loop_nearest_low(struct cover_run *run);
void cover_loop_soft(struct cover_run *run);
void cover_loop_wide(struct cover_run *run);

enum loop { LOOP_OTHER, LOOP_NEAREST, LOOP_NEAREST_LOW, LOOP_SOFT };

int cover_tiles_drawing; /* a frame, read in gl_tile_rows.S */
static int in_quad;
static int has_rows; /* the GL calls cover_tiles_row */

static struct {
    uint8_t *states;        /* a byte for each tile, NULL without memory */
    struct column *columns; /* COLUMNS of them */
    const uint8_t *surface; /* of the frame */
    uint16_t *picture;      /* and the pixels of it */
} now;

static uint32_t ground;        /* two pixels of the background */
static cover_ground_fn *paint; /* NULL: it is plain */
static int is_open;            /* the background is not painted yet */

/* The quad being drawn. */
static struct {
    uint8_t number; /* 1 to 255. `columns` is cleared before it starts again. */
    int checked, upright;
    draw_fn *draw; /* without round corners */
    const struct cover_quad *corners;
    const uint16_t *depth; /* the buffer */
    enum loop loop;
    const uint8_t *texels;
    int32_t down;     /* from the upper texels of a soft picture to the lower ones */
    int32_t to_upper; /* from t to them */
    const struct cover_lift_service *lift;
} quad;

struct column {
    /* A cache line for what each tile needs. */
    uint32_t near[TILE / 2];  /* the depths of its pixels, two in a word */
    int32_t inverse, s;       /* 1/w and s at the left side */
    uint8_t near_of, side_of; /* the quad they are for, as `texels_of` */
    uint8_t texels_of;
    uint8_t wide; /* four texels to a pixel */
    uint32_t unused;
    const uint8_t *texels[TILE * 4]; /* at the upper end, for each pixel */
};

enum { CACHE_LINE = 32, STATES_BYTES = TILES_ACROSS * TILES_DOWN };

#ifdef __arm__
_Static_assert(sizeof(struct column) % CACHE_LINE == 0, "cache lines");
_Static_assert(COVER_TILES_MEMORY >=
                   CACHE_LINE - 1 + COLUMNS * sizeof(struct column) + STATES_BYTES,
               "cover_tiles.h");
#endif

void cover_tiles_set_memory(void *block)
{
    uintptr_t at = ((uintptr_t)block + CACHE_LINE - 1) & ~(uintptr_t)(CACHE_LINE - 1);
    now.columns = block ? (struct column *)at : NULL;
    now.states = block ? (uint8_t *)(now.columns + COLUMNS) : NULL;
    now.surface = NULL;
}

static const void *picked; /* the draw function, where it is in gl_texture_loops.c */

int cover_tiles_has_depths(void)
{
    return cover_tiles_drawing;
}

int cover_tiles_paint_with(cover_ground_fn *with)
{
    if (!is_open)
        return 0;
    paint = with;
    return 1;
}

static void paint_ground(int column, int row, int count)
{
    if (paint) {
        paint(now.picture, column, row, count);
        return;
    }
    word *to = (word *)(now.picture + (row * TILES_ACROSS * TILE + column) * TILE);
    for (int y = 0; y < TILE; y++, to += (TILES_ACROSS - count) * TILE / 2)
        for (int i = 0; i < count; i++, to += 4)
            to[0] = ground, to[1] = ground, to[2] = ground, to[3] = ground;
}

static void paint_tile(const uint8_t *state)
{
    int at = state - now.states, row = (at * 1639) >> 16; /* at / TILES_ACROSS */
    paint_ground(at - row * TILES_ACROSS, row, 1);
}

static void paint_rest(void)
{
    const uint8_t *state = now.states;
    for (int row = 0; row < TILES_DOWN; row++, state += TILES_ACROSS)
        for (int column = 0; column < TILES_ACROSS;) {
            int from = column;
            while (column < TILES_ACROSS && state[column] == TILE_EMPTY)
                column++;
            if (column > from)
                paint_ground(from, row, column - from);
            else
                column++;
        }
    is_open = 0;
}

static inline int is_layered(int state)
{
    return state >= TILE_LAYERS;
}

static inline int layers_of(int state)
{
    return state == TILE_EMPTY     ? 0
           : state == TILE_UNIFORM ? 1
                                   : state - TILE_LAYERS + 1;
}

/* The two pixels in the lower bits of a mask. */
static const uint32_t PAIRS[4] = {0, 0xffff, 0xffff0000, 0xffffffff};

/* Writes the depths of all layers over the layers themselves. */
static void spread_layers(uint8_t *state, word *depth)
{
    struct layer layers[LAYERS];
    int count = layers_of(*state);
    for (unsigned i = 0; i < count * sizeof layers[0] / 4; i++)
        ((word *)layers)[i] = depth[i];
    *state = TILE_FULL;
    for (int i = 0; i < TILE * TILE / 2; i += 4)
        depth[i] = depth[i + 1] = depth[i + 2] = depth[i + 3] = 0xffffffff;
    for (const struct layer *at = layers; at < layers + count; at++) {
        const uint8_t *rows = (const uint8_t *)at->pixels;
        word *to = depth;
        for (int y = 0; y < TILE; y++, to += TILE / 2) {
            uint32_t bits = rows[y];
            if (bits == 0xff) {
                to[0] = at->near[0], to[1] = at->near[1];
                to[2] = at->near[2], to[3] = at->near[3];
                continue;
            }
            for (int i = 0; bits; i++, bits >>= 2) {
                uint32_t pair = PAIRS[bits & 3];
                to[i] = (to[i] & ~pair) | (at->near[i] & pair);
            }
        }
    }
}

void cover_tiles_spread(uint8_t *state, uint16_t *depth)
{
    word *to = (word *)depth;
    if (*state == TILE_FULL)
        return;
    if (is_layered(*state)) {
        spread_layers(state, to);
        return;
    }
    if (*state == TILE_EMPTY && is_open)
        paint_tile(state);
    uint32_t a = 0xffffffff, b = a, c = a, d = a;
    if (*state == TILE_UNIFORM)
        a = to[0], b = to[1], c = to[2], d = to[3];
    *state = TILE_FULL;
    for (int i = 0; i < TILE; i++, to += 4)
        to[0] = a, to[1] = b, to[2] = c, to[3] = d;
}

/* The layer that has a pixel of a layered tile, or NULL. */
static inline struct layer *layer_at(uint8_t state, uint16_t *depth, int x, int y)
{
    struct layer *at = (struct layer *)(void *)depth;
    const struct layer *end = at + layers_of(state);
    uint32_t bit = 1u << ((y & 3) * 8 + (x & 7));
    for (; at < end; at++)
        if (at->pixels[y >> 2 & 1] & bit)
            return at;
    return NULL;
}

static inline uint16_t *depths_at(int x, int y)
{
    return RV_FIELD(now.surface, GameSurface_depth, uint16_t *) +
           ((y >> 3) * TILES_ACROSS + (x >> 3)) * TILE * TILE;
}

uint16_t cover_tiles_depth(int x, int y)
{
    uint8_t state = now.states[(y >> 3) * TILES_ACROSS + (x >> 3)];
    uint16_t *depth = depths_at(x, y);
    if (state == TILE_EMPTY)
        return 0xffff;
    if (state == TILE_UNIFORM)
        return depth[x & 7];
    if (state == TILE_FULL)
        return depth[(y & 7) * TILE + (x & 7)];
    const struct layer *layer = layer_at(state, depth, x, y);
    return layer ? ((const uint16_t *)(const void *)layer->near)[x & 7] : 0xffff;
}

void cover_tiles_set_depth(int x, int y, uint16_t to)
{
    uint8_t *state = &now.states[(y >> 3) * TILES_ACROSS + (x >> 3)];
    uint16_t *depth = depths_at(x, y);
    if (is_layered(*state)) {
        struct layer *before = layer_at(*state, depth, x, y);
        struct layer *at = (struct layer *)(void *)depth;
        uint32_t bit = 1u << ((y & 3) * 8 + (x & 7));
        for (int i = layers_of(*state); i; i--, at++)
            if (((const uint16_t *)(const void *)at->near)[x & 7] == to) {
                if (before)
                    before->pixels[y >> 2 & 1] &= ~bit;
                at->pixels[y >> 2 & 1] |= bit;
                return;
            }
    }
    cover_tiles_spread(state, depth);
    depth[(y & 7) * TILE + (x & 7)] = to;
}

/* The rows of a layer that have the pixels of a column. */
static inline unsigned rows_in(const struct layer *layer, int column)
{
    enum { FIRST_BITS = 0x01010101, GATHER = 0x10204080 };

    uint32_t upper = layer->pixels[0] >> column & FIRST_BITS;
    uint32_t lower = layer->pixels[1] >> column & FIRST_BITS;
    return upper * GATHER >> 28 | lower * GATHER >> 28 << 4;
}

struct depth_rows cover_tiles_compare(int x, int y, int32_t least, int32_t most)
{
    struct depth_rows out = {0, 0xff};
    int state = now.states[(y >> 3) * TILES_ACROSS + (x >> 3)], column = x & 7;
    if (state == TILE_EMPTY)
        return out;
    const uint16_t *depth = depths_at(x, y);
    if (state == TILE_UNIFORM) {
        out.nearer = depth[column] < least ? 0xff : 0;
        out.further = depth[column] > most ? 0xff : 0;
        return out;
    }
    if (state == TILE_FULL) {
        out.further = 0;
        for (int row = 0; row < TILE; row++, depth += TILE) {
            out.nearer |= (unsigned)(depth[column] < least) << row;
            out.further |= (unsigned)(depth[column] > most) << row;
        }
        return out;
    }
    const struct layer *at = (const struct layer *)(const void *)depth;
    for (int i = layers_of(state); i; i--, at++) {
        int32_t value = ((const uint16_t *)(const void *)at->near)[column];
        if (value > most)
            continue;
        unsigned rows = rows_in(at, column);
        out.further &= ~rows;
        if (value < least)
            out.nearer |= rows;
    }
    return out;
}

static inline int32_t times(int32_t a, int32_t b)
{
#ifdef __arm__
    uint32_t low;
    int32_t high;
    __asm__("smull %0, %1, %2, %3" : "=&r"(low), "=&r"(high) : "r"(a), "r"(b));
    return (int32_t)(low >> 16 | (uint32_t)high << 16);
#else
    return (int32_t)(((int64_t)a * b) >> 16);
#endif
}

static inline int32_t size(int32_t value)
{
    return value < 0 ? -value : value;
}

/* The picture's functions as Apple picks them, before other extensions put theirs in. */
static uint32_t select_functions(void *tile, const void *next)
{
    uint32_t result = rv_hook_next(next, (uint32_t)tile, 0, 0, 0, 0, 0);
    const void *draw = RV_FIELD(tile, GLTile_draw_function, const void *);
    int plain =
        (draw == (const void *)gl_linear_loop || draw == (const void *)gl_near_loop) &&
        RV_FIELD(tile, GLTile_cover_tile_function, const void *) ==
            (const void *)GLTile_TestDepth;
    picked = plain ? draw : NULL;
    return result;
}

static void begin_quad(void)
{
    in_quad = cover_tiles_drawing;
    quad.checked = 0;
    picked = NULL;
    if (++quad.number == 0) {
        /* Now Playing draws its cover without the memory. */
        for (int i = 0; now.columns && i < COLUMNS; i++)
            now.columns[i].near_of = now.columns[i].side_of = now.columns[i].texels_of =
                0;
        quad.number = 1;
    }
}

/* A cover or a reflection. */
static uint32_t draw_quad(uint32_t mesh, const void *next)
{
    begin_quad();
    uint32_t result = rv_hook_next(next, mesh, 0, 0, 0, 0, 0);
    in_quad = 0;
    return result;
}

static uint32_t draw_frame(uint32_t list, const void *next)
{
    uint32_t result = rv_hook_next(next, list, 0, 0, 0, 0, 0);
    cover_tiles_drawing = 0;
    return result;
}

/* Which loop in cover_loops.S draws the quad. */
static void find_loop(const void *tile)
{
    enum { ROW_LOG2 = 7, HALF_TEXEL = 0x100 };

    const uint8_t *texture = RV_FIELD(tile, GLTile_texture, const uint8_t *);
    int high = RV_FIELD(texture, GLTexture_height_log2, int);
    quad.loop = LOOP_OTHER;
    quad.lift = NULL;
    if (RV_FIELD(texture, GLTexture_width_log2, int) != ROW_LOG2)
        return;
    if ((const void *)quad.draw != picked) {
        quad.lift = (rv_extension_service)(COVER_LIFT_EXTENSION);
        if (!quad.lift || quad.lift->id != COVER_LIFT_ID ||
            quad.lift->draw != (void *)quad.draw)
            return;
    }
    quad.texels = RV_FIELD(texture, GLTexture_texels, const uint8_t *);
    if (gl_soft_textures && high == 7 && !quad.lift) {
        quad.loop = LOOP_SOFT;
        quad.down = gl_soft_textures;
        quad.to_upper = ((quad.down - HALF_TEXEL) >> 1) - (quad.down >> 1);
    } else if (!gl_soft_textures && picked == (const void *)gl_near_loop) {
        quad.loop = high == 7   ? LOOP_NEAREST
                    : high == 6 ? LOOP_NEAREST_LOW
                                : LOOP_OTHER;
        quad.down = quad.to_upper = 0;
    }
}

static void check_quad(void *tile, const struct planes *planes)
{
    const uint8_t *surface = RV_FIELD(tile, GLTile_surface, const uint8_t *);
    const struct cover_curve_service *curve =
        (rv_extension_service)(COVER_CURVE_EXTENSION);
    int known = !curve || curve->id == COVER_CURVE_ID;
    quad.checked = 1;
    quad.depth = RV_FIELD(surface, GameSurface_depth, const uint16_t *);
    quad.corners = known && curve ? curve->quad() : NULL;
    quad.draw = quad.corners ? (draw_fn *)quad.corners->draw
                             : RV_FIELD(tile, GLTile_draw_function, draw_fn *);
    quad.upright = surface == now.surface && picked && known && !planes->w.down &&
                   !planes->depth.down && !planes->times_w[S].down &&
                   RV_FIELD(tile, GLTile_varying_count, int32_t) == VARYINGS &&
                   !RV_FIELD(tile, GLTile_mipmaps, uint16_t);
    if (quad.upright)
        find_loop(tile);
}

void cover_tiles_spread_row(const void *tile, int end, int x)
{
    const uint8_t *surface = RV_FIELD(tile, GLTile_surface, const uint8_t *);
    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    if (surface != now.surface)
        return;
    int at = (depth - RV_FIELD(surface, GameSurface_depth, const uint16_t *)) /
             (TILE * TILE);
    for (; x < end; x += TILE, depth += TILE * TILE)
        cover_tiles_spread(&now.states[at++], depth);
}

/* The depths of a tile's pixels. Returns 0 where one is out of range. */
static __attribute__((noinline)) int find_near(struct column *column, int32_t depth,
                                               int32_t step)
{
    if ((uint32_t)(depth | (depth + step) | (depth + (TILE - 1) * step)) >= 0x80000)
        return 0;
    for (int i = 0; i < TILE / 2; i++, depth += 2 * step)
        column->near[i] = (uint32_t)(depth >> 4) | (uint32_t)((depth + step) >> 4)
                                                       << 16;
    column->near_of = quad.number;
    return 1;
}

static __attribute__((noinline)) void find_side(struct column *column, int32_t w,
                                                int32_t s)
{
    column->side_of = quad.number;
    column->inverse = GLFixed_Invert(w);
    column->s = times(s, column->inverse);
}

static inline int32_t within(int32_t value, int32_t most)
{
    return value < 0 ? 0 : value > most ? most : value;
}

/* The texels of a column of tiles, from s at both sides. gl_soft_texture.S describes
 * where those of a soft picture lie. */
static __attribute__((noinline)) void find_texels(struct column *column, int32_t left,
                                                  int32_t right)
{
    enum { HALF_TEXEL = 0x100, WIDEST = 0x2000, TWO_PAIRS = 0x200, ALL_FOUR = 0x300 };

    const uint8_t **to = column->texels, *first = quad.texels;
    int32_t step = (right - left) >> 3, s = left;
    column->texels_of = quad.number;
    column->wide = 0;
    if (quad.loop != LOOP_SOFT) {
        for (int i = 0; i < TILE; i++, s += step)
            *to++ = first + (within(s, WHOLE - 1) >> 9 << 1);
        return;
    }
    int32_t half = size(step >> 1);
    half = half < WIDEST ? half : WIDEST;
    int32_t apart = half < HALF_TEXEL ? HALF_TEXEL : half;
    if (apart >= TWO_PAIRS)
        apart += apart >> 1;
    s -= apart >> 1;
    int32_t most = WHOLE - 1 - apart;
    column->wide = apart >= ALL_FOUR;
    if (column->wide)
        apart = half >> 1;
    for (int i = 0; i < TILE; i++, s += step) {
        int32_t at = within(s, most);
        for (int k = column->wide ? 4 : 2; k; k--, at += apart)
            *to++ = first + (at >> 9 << 1);
    }
}

/* Whether all places of a tile lie inside the picture. The last pixels of a row can lie
 * up to 7 before the value at the right side. */
static inline int is_inside(const struct varying *t, int32_t down)
{
    int32_t a = t->left, b = t->right, c = a + (TILE - 1) * t->left_step,
            d = b + (TILE - 1) * t->right_step;
    int32_t all = a | b | c | d | (a - TILE) | (b - TILE) | (c - TILE) | (d - TILE);
    all |= (a + down) | (b + down) | (c + down) | (d + down);
    return (uint32_t)all < WHOLE;
}

/* Draws the rows that have places outside the picture and takes them out of the
 * coverage. Such a place gets the texel at the end. */
static __attribute__((noinline)) void draw_clamped(struct cover_run *run, int each)
{
    const uint32_t HALVES = 0xf7de;
    int high = quad.loop == LOOP_NEAREST_LOW ? 6 : 7;
    int32_t most = WHOLE - 1 - quad.down;
    for (int y = 0; y < TILE; y++) {
        unsigned bits = run->coverage[y];
        int32_t at = run->t.left + y * run->t.left_step;
        int32_t step = (run->t.right + y * run->t.right_step - at) >> 3;
        int32_t end = at + (TILE - 1) * step;
        if (!bits ||
            (uint32_t)(at | end | (at + quad.down) | (end + quad.down)) < WHOLE)
            continue;
        run->coverage[y] = 0;
        const uint8_t *const *column = run->columns;
        uint16_t *to = run->to + y * TILES_ACROSS * TILE;
        for (int x = 0; bits >> x; x++, at += step, column += each) {
            if (!(bits >> x & 1))
                continue;
            int32_t t = within(at, most);
            int32_t upper = t >> (16 - high) << 8, lower = (t + quad.down) >> 9 << 8;
            uint32_t a = *(const uint16_t *)(const void *)(column[0] + upper);
            if (each > 1) {
                uint32_t b = *(const uint16_t *)(const void *)(column[1] + lower);
                a = (a & b) + (((a ^ b) & HALVES) >> 1);
            }
            if (each > 2) {
                uint32_t b = *(const uint16_t *)(const void *)(column[2] + upper);
                uint32_t c = *(const uint16_t *)(const void *)(column[3] + lower);
                b = (b & c) + (((b ^ c) & HALVES) >> 1);
                a = (a | b) - (((a ^ b) & HALVES) >> 1);
            }
            if (each == 1)
                a += run->lift[x & 1 ? y ^ 1 : y];
            to[x] = (uint16_t)a;
        }
    }
}

/* A tile with its place in the picture. */
struct place {
    void *tile;
    struct varying *varyings;
    uint16_t *color;
    struct column *column;
    struct varying t;
};

/* What the GL's own functions need. */
static void set_varyings(const struct place *at)
{
    struct varying *s = &at->varyings[S];
    s->left = at->column[0].s;
    s->right = at->column[1].s;
    s->left_step = s->right_step = 0;
    at->varyings[T] = at->t;
    RV_FIELD(at->tile, GLTile_color, uint16_t *) = at->color;
}

static struct cover_run run;

/* Draws the pixels in `shown`, a byte to a row. */
static void draw(const struct place *at, const uint32_t shown[2])
{
    struct column *column = at->column;
    if (quad.loop == LOOP_OTHER) {
        uint32_t coverage[2] = {shown[0], shown[1]};
        set_varyings(at);
        quad.draw(at->tile, at->varyings, (uint8_t *)coverage);
        return;
    }
    if (column->texels_of != quad.number)
        find_texels(column, column[0].s, column[1].s);
    run.columns = column->texels;
    run.to = at->color;
    run.t = at->t;
    run.t.left += quad.to_upper;
    run.t.right += quad.to_upper;
    ((word *)run.coverage)[0] = shown[0];
    ((word *)run.coverage)[1] = shown[1];
    int inside = is_inside(&run.t, quad.down);
    if (quad.loop == LOOP_SOFT) {
        run.down = (uint32_t)quad.down * 0x10001u;
        if (!inside)
            draw_clamped(&run, column->wide ? 4 : 2);
        if (column->wide)
            cover_loop_wide(&run);
        else
            cover_loop_soft(&run);
        return;
    }
    if (!quad.lift || !quad.lift->lift(run.to, &at->t.left, run.lift))
        for (int i = 0; i < TILE; i++)
            run.lift[i] = 0;
    if (!inside)
        draw_clamped(&run, 1);
    if (quad.loop == LOOP_NEAREST)
        cover_loop_nearest(&run);
    else
        cover_loop_nearest_low(&run);
}

/* The shape in a row of tiles: its rows, and the part that all of them have. */
struct span_rows {
    int32_t first, end;
    uint32_t pixels[2]; /* for a tile between `first` and `end` */
    int even;           /* all rows are the same */
};

/* The pixels of a row from x on that lie between both ends. */
static inline uint32_t span_bits(int32_t first, int32_t end, int32_t x)
{
    first -= x;
    end -= x;
    if (end <= 0 || first >= TILE || first >= end)
        return 0;
    uint32_t bits = 0xff;
    if (first > 0)
        bits = bits << first & 0xff;
    if (end < TILE)
        bits &= 0xffu >> (TILE - end);
    return bits;
}

static void find_span_rows(const uint16_t *spans, struct span_rows *out)
{
    const word *ends = (const word *)spans;
    uint32_t change = 0;
    for (int y = 1; y < TILE; y++)
        change |= ends[0] ^ ends[y];
    out->even = !change;
    if (!change) { /* the upright sides of a cover, between its corners */
        out->first = spans[0];
        out->end = spans[1];
        return;
    }
    int32_t first = 0, end = TILES_ACROSS * TILE;
    for (int half = 0; half < 2; half++) {
        uint32_t rows = 0;
        for (uint32_t row = 0xff; row; row <<= 8, spans += 2) {
            int32_t from = spans[0], to = spans[1];
            if (from >= to)
                continue;
            first = from > first ? from : first;
            end = to < end ? to : end;
            rows |= row;
        }
        out->pixels[half] = rows;
    }
    out->first = first;
    out->end = end;
}

/* Adds the pixels that hide what lies behind. */
static void add_layer(uint8_t *state, struct layer *layers,
                      const uint32_t near[TILE / 2], const uint32_t pixels[2])
{
    int count = layers_of(*state);
    if ((pixels[0] & pixels[1]) == 0xffffffff) {
        count = 0;
        *state = TILE_UNIFORM;
    } else {
        for (int i = 0; i < count; i++) {
            layers[i].pixels[0] &= ~pixels[0];
            layers[i].pixels[1] &= ~pixels[1];
        }
        *state = (uint8_t)(TILE_LAYERS + count);
    }
    struct layer *to = &layers[count];
    to->near[0] = near[0], to->near[1] = near[1];
    to->near[2] = near[2], to->near[3] = near[3];
    to->pixels[0] = pixels[0], to->pixels[1] = pixels[1];
}

/* Whether the curve of a corner can reach into the tile. */
static inline int at_corner(const struct cover_quad *corners, int32_t left,
                            int32_t right, const struct varying *t)
{
    int32_t reach = corners->reach, far = WHOLE - reach;
    if (left >= reach && right >= reach && left <= far && right <= far)
        return 0;
    int32_t left_end = t->left + TILE * t->left_step;
    int32_t right_end = t->right + TILE * t->right_step;
    reach = corners->reach_down + 2 * size(t->left_step);
    if (t->left < reach || t->right < reach || left_end < reach || right_end < reach)
        return 1;
    far = WHOLE - reach;
    return corners->both_ends &&
           (t->left > far || t->right > far || left_end > far || right_end > far);
}

/* A tile whose depths are written, with the depth test on each of them. */
static __attribute__((noinline)) void draw_full(const struct place *at, uint8_t *state,
                                                uint16_t *depth, const uint16_t *spans,
                                                struct row *row, struct planes *planes,
                                                int32_t x, int may_cut)
{
    void *tile = at->tile;
    int32_t old_x = planes->x, old_depth = planes->depth.value;
    cover_tiles_spread(state, depth);
    set_varyings(at);
    RV_FIELD(tile, GLTile_depth, uint16_t *) = depth;
    planes->x = x;
    planes->depth.value += (x - old_x) * planes->depth.across;
    uint32_t covered;
    if (x >= row->whole && x < row->whole_end)
        covered = RV_FIELD(tile, GLTile_cover_tile_function,
                           cover_all_fn *)(tile, planes, row->coverage);
    else if (may_cut)
        covered = RV_FIELD(tile, GLTile_cover_spans_function,
                           cover_spans_fn *)(tile, planes, spans, row->coverage);
    else
        covered = gl_test_depth_spans(tile, planes, spans, row->coverage);
    planes->x = old_x;
    planes->depth.value = old_depth;
    if (!covered)
        return;
    if (may_cut)
        RV_FIELD(tile, GLTile_draw_function, draw_fn *)(tile, at->varyings,
                                                        row->coverage);
    else
        draw(at, (const uint32_t *)(const void *)row->coverage);
}

/* Draws a row of tiles in place of the loop in GLTile_FillPolygon. Returns 0 where that
 * loop has to do it. */
int cover_tiles_row(void *tile, const uint16_t *spans, struct row *row,
                    struct planes *planes)
{
    if (in_quad && !quad.checked)
        check_quad(tile, planes);
    if (!in_quad || !quad.upright) {
        cover_tiles_spread_row(tile, row->end, planes->x);
        return 0;
    }

    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    uint16_t *const color = RV_FIELD(tile, GLTile_color, uint16_t *);
    const int32_t x0 = planes->x, end = row->end, whole = row->whole,
                  whole_end = row->whole_end;
    const int32_t t_across = planes->times_w[T].across,
                  t_down = planes->times_w[T].down;
    const int first = (depth - quad.depth) / (TILE * TILE);
    const int y = first / TILES_ACROSS * TILE, number = quad.number;
    uint8_t *state = &now.states[first];
    struct span_rows rows;
    struct place at;
    int32_t t = planes->times_w[T].value;
    /* The right side of the last tile drawn, for a tile at x. */
    int32_t known_until = -1;
    int rows_known = 0;
    at.tile = tile;
    at.varyings = (struct varying *)((uint8_t *)row - 9 * sizeof(struct varying));
    at.column = &now.columns[x0 / TILE];

    for (int32_t x = x0; x < end;
         x += TILE, t += t_across, depth += TILE * TILE, state++, at.column++) {
        struct column *column = at.column;
        int can_layer =
            *state != TILE_FULL && *state != TILE_LAYERS + LAYERS - 1 &&
            (column->near_of == number ||
             find_near(column, planes->depth.value + (x - x0) * planes->depth.across,
                       planes->depth.across));
        struct layer *layers = (struct layer *)(void *)depth;
        uint32_t shown[2] = {0xffffffff, 0xffffffff};
        if (can_layer) {
            if (x < whole || x >= whole_end) {
                if (!rows_known)
                    find_span_rows(spans, &rows);
                rows_known = 1;
                if (rows.even)
                    shown[0] = shown[1] =
                        span_bits(rows.first, rows.end, x) * 0x01010101u;
                else if (x >= rows.first && x + TILE <= rows.end)
                    shown[0] = rows.pixels[0], shown[1] = rows.pixels[1];
                else
                    cover_mask_spans(spans, x, shown);
            }
            if (!cover_mask_visible(column->near, layers, layers_of(*state), shown))
                continue;
        }

        for (int side = 0; side < 2; side++)
            if (column[side].side_of != number) {
                int steps = (x - x0) / TILE + side;
                find_side(&column[side], planes->w.value + steps * planes->w.across,
                          planes->times_w[S].value + steps * planes->times_w[S].across);
            }
        if (known_until == x) {
            at.t.left = at.t.right;
            at.t.left_step = at.t.right_step;
        } else {
            at.t.left = times(t, column[0].inverse);
            at.t.left_step = (times(t + t_down, column[0].inverse) - at.t.left) >> 3;
        }
        at.t.right = times(t + t_across, column[1].inverse);
        at.t.right_step =
            (times(t + t_across + t_down, column[1].inverse) - at.t.right) >> 3;
        known_until = x + TILE;
        at.color = color + (x - x0);

        int may_cut =
            quad.corners && at_corner(quad.corners, column[0].s, column[1].s, &at.t);
        if (!can_layer) {
            draw_full(&at, state, depth, spans, row, planes, x, may_cut);
            continue;
        }
        int to_paint = *state == TILE_EMPTY && is_open;
        if (may_cut) {
            const int32_t s[4] = {column[0].s, 0, column[1].s, 0};
            uint32_t kept[2];
            if (to_paint) /* the pixels on the curve keep what is there */
                paint_tile(state);
            to_paint = 0;
            enum cover_tile_place where = quad.corners->cut(
                s, &at.t.left, at.color, (uint8_t *)shown, (uint8_t *)kept);
            if (where == COVER_TILE_OUTSIDE)
                continue;
            if (where == COVER_TILE_CUT) {
                add_layer(state, layers, column->near, kept);
                draw(&at, shown);
                quad.corners->cut_drawn(tile, x, y, (const uint16_t *)column->near);
                continue;
            }
        }
        if (to_paint && (shown[0] & shown[1]) != 0xffffffff)
            paint_tile(state);
        add_layer(state, layers, column->near, shown);
        draw(&at, shown);
    }
    return 1;
}

void cover_tiles_rows_bound(int bound)
{
    has_rows = bound;
}

/* The surface of the frame, or NULL for one that tiles do not fit. */
static const uint8_t *surface_of(const uint8_t *context)
{
    const uint8_t *tile =
        context ? RV_FIELD(context, GLContext_tile, const uint8_t *) : NULL;
    const uint8_t *surface =
        tile ? RV_FIELD(tile, GLTile_surface, const uint8_t *) : NULL;
    if (!has_rows || !now.states || !surface ||
        !RV_FIELD(surface, GameSurface_pixels, void *) ||
        !RV_FIELD(surface, GameSurface_depth, void *) ||
        RV_FIELD(surface, GameSurface_width, int32_t) != TILES_ACROSS * TILE ||
        RV_FIELD(surface, GameSurface_height, int32_t) != TILES_DOWN * TILE ||
        RV_FIELD(surface, GameSurface_depth_mode, uint8_t))
        return NULL;
    return surface;
}

/* The firmware turns the colour into that of a pixel. */
static uint32_t clear_color(uint32_t bits, const void *next)
{
    static int32_t last[4];
    static int known;
    const uint8_t *context = GLContext_GetCurrent();
    const uint8_t *surface = surface_of(context);
    is_open = 0;
    paint = NULL;
    if (bits != GL_ColorBufferBit || !surface)
        return rv_hook_next(next, bits, 0, 0, 0, 0, 0);
    const int32_t *color = (const int32_t *)(context + GLContext_clear_color);
    now.picture = RV_FIELD(surface, GameSurface_pixels, uint16_t *);
    for (int i = 0; i < 4; i++) {
        known &= last[i] == color[i];
        last[i] = color[i];
    }
    if (!known) {
        rv_hook_next(next, bits, 0, 0, 0, 0, 0);
        ground = now.picture[0] * 0x10001u;
        known = 1;
    }
    now.picture[0] = (uint16_t)ground;
    is_open = 1;
    return 0;
}

/* The frame starts here: nothing is drawn yet. */
static uint32_t clear_depth(uint32_t bits, const void *next)
{
    now.surface = surface_of(GLContext_GetCurrent());
    uint32_t *to = (uint32_t *)(void *)now.states;
    for (unsigned i = 0; to && i < STATES_BYTES / 4; i++)
        to[i] = 0;
    if (bits != GL_DepthBufferBit || !now.surface) {
        cover_tiles_drawing = 0;
        if (is_open)
            paint_rest();
        return rv_hook_next(next, bits, 0, 0, 0, 0, 0);
    }
    cover_tiles_drawing = 1;
    return 0;
}

/* The colours behind the edges of the covers are read after this. */
static uint32_t draw_list(uint32_t list, const void *next)
{
    uint32_t result = rv_hook_next(next, list, 0, 0, 0, 0, 0);
    if (is_open)
        paint_rest();
    return result;
}

/* Apple's edge blending at rest mixes a pixel with the one above it, so the background
 * has to be there. */
static uint32_t smooth_center(uint32_t buffer, const void *next)
{
    if (is_open)
        paint_rest();
    return rv_hook_next(next, buffer, 0, 0, 0, 0, 0);
}

static uint32_t smooth_side(uint32_t buffer, uint32_t place, const void *next)
{
    if (is_open)
        paint_rest();
    return rv_hook_next(next, buffer, place, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_CoverFlowView_RenderFrame_ClearColor_call, clear_color),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_DrawList_call, draw_frame, AFTER_COVERS),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_DrawList_call, draw_list, INNERMOST),
    RV_HOOK_FILTER_AT(RV_SITE_ArtworkRenderer_Draw_Cover_call, draw_quad, INNERMOST),
    RV_HOOK_FILTER_AT(RV_SITE_ArtworkRenderer_Draw_Reflection_call, draw_quad,
                      INNERMOST),
    RV_HOOK_FILTER(RV_SITE_CoverFlowView_RenderFrame_ClearDepth_call, clear_depth),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowEdges_SmoothCenter_entry, smooth_center,
                      INNERMOST),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowEdges_SmoothSide_entry, smooth_side, INNERMOST),
    RV_HOOK_FILTER_AT(RV_SITE_GLContext_BeginDraw_SelectFunctions_call,
                      select_functions, INNERMOST),
};

const struct fix cover_tiles = FIX(hooks);
