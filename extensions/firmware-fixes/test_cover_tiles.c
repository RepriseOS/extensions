/* SPDX-License-Identifier: GPL-3.0-only */

/* The depths of a Cover Flow frame against a buffer with a depth for each pixel, and
 * the background against the tiles the covers leave open. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixes/cover_tiles.c"

enum { WIDTH = TILES_ACROSS * TILE, HEIGHT = TILES_DOWN * TILE, FAR = 0xffff };

enum { GROUND = 0x1234, COVER = 0x4321, OLD = 0x5555 };

enum { SMOOTHING = 0x5000 };

static uint8_t surface[0x100], gl_tile[0x100], context[0x1000];
static uint16_t depths[WIDTH * HEIGHT], pixels[WIDTH * HEIGHT];
static uint16_t plain[HEIGHT][WIDTH];
static int cleared, smoothed, painted[TILES_DOWN][TILES_ACROSS];

int32_t gl_soft_textures;

void *GLContext_GetCurrent(void)
{
    return context;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    (void)next, (void)b, (void)c, (void)d, (void)e, (void)f;
    if (a == GL_ColorBufferBit) {
        cleared++;
        for (int i = 0; i < WIDTH * HEIGHT; i++)
            pixels[i] = GROUND;
    }
    if (a == SMOOTHING) { /* Apple reads the pixels around the edges */
        smoothed++;
        for (int i = 0; i < WIDTH * HEIGHT; i++)
            assert(pixels[i] != OLD);
    }
    return 0;
}

/* cover_masks.S */
void cover_mask_spans(const uint16_t *spans, int32_t x, uint32_t out[2])
{
    for (int y = 0; y < TILE; y++)
        ((uint8_t *)out)[y] = (uint8_t)span_bits(spans[2 * y], spans[2 * y + 1], x);
}

uint32_t cover_mask_visible(const uint32_t near[TILE / 2], const struct layer *layers,
                            int count, uint32_t out[2])
{
    for (; count; count--, layers++)
        for (int i = 0; i < TILE * TILE; i++)
            if (((const uint16_t *)near)[i % TILE] >=
                ((const uint16_t *)layers->near)[i % TILE])
                out[i / 32] &= ~(layers->pixels[i / 32] & 1u << i % 32);
    return out[0] | out[1];
}

/* Nothing here draws. */
int32_t(GLFixed_Invert)(int32_t value)
{
    return value;
}

uint32_t(GLTile_TestDepth)(void *tile, void *planes, uint8_t *mask)
{
    (void)tile, (void)planes, (void)mask;
    abort();
}

uint32_t gl_test_depth_spans(void *tile, void *planes, const uint16_t *spans,
                             uint8_t *mask)
{
    (void)tile, (void)planes, (void)spans, (void)mask;
    abort();
}

void gl_linear_loop(void *tile, void *varyings, const void *coverage)
{
    (void)tile, (void)varyings, (void)coverage;
    abort();
}

void gl_near_loop(void *tile, void *varyings, const void *coverage)
{
    (void)tile, (void)varyings, (void)coverage;
    abort();
}

void cover_loop_nearest(struct cover_run *with)
{
    (void)with;
    abort();
}

void cover_loop_nearest_low(struct cover_run *with)
{
    (void)with;
    abort();
}

void cover_loop_soft(struct cover_run *with)
{
    (void)with;
    abort();
}

void cover_loop_wide(struct cover_run *with)
{
    (void)with;
    abort();
}

const void *(rv_extension_service)(const char *id)
{
    (void)id;
    return NULL;
}

static struct {
    struct column columns[COLUMNS];
    uint8_t states[STATES_BYTES + CACHE_LINE];
} memory;

static int any(int below)
{
    return rand() % below;
}

static void start_frame(void)
{
    RV_FIELD(context, GLContext_tile, void *) = gl_tile;
    RV_FIELD(gl_tile, GLTile_surface, void *) = surface;
    RV_FIELD(surface, GameSurface_pixels, uint16_t *) = pixels;
    RV_FIELD(surface, GameSurface_depth, uint16_t *) = depths;
    RV_FIELD(surface, GameSurface_width, int32_t) = WIDTH;
    RV_FIELD(surface, GameSurface_height, int32_t) = HEIGHT;
    for (int i = 0; i < WIDTH * HEIGHT; i++) {
        depths[i] = (uint16_t)rand(); /* what the last frame left */
        pixels[i] = OLD;
        plain[i / WIDTH][i % WIDTH] = FAR;
    }
    clear_color(GL_ColorBufferBit, NULL);
    clear_depth(GL_DepthBufferBit, NULL);
    assert(cover_tiles_has_depths() && pixels[0] == GROUND);
}

/* A part of a cover in one tile, as cover_tiles_row takes it. */
static void cover_tile(int column, int row)
{
    uint8_t *state = &now.states[row * TILES_ACROSS + column];
    uint16_t *depth = depths_at(column * TILE, row * TILE);
    uint32_t near[TILE / 2], shown[2] = {0xffffffff, 0xffffffff};
    int start = 1000 * (1 + any(4)) + any(3), step = any(5) - 2;
    for (int x = 0; x < TILE; x++)
        ((uint16_t *)near)[x] = (uint16_t)(start + x * step);
    if (any(3)) {
        uint16_t spans[2 * TILE];
        int first = any(12) - 2, end = any(12), slant = any(3) - 1, even = any(2);
        for (int y = 0; y < TILE; y++) {
            int from = first + (even ? 0 : y * slant),
                to = end + (even ? 0 : y * slant);
            spans[2 * y] = (uint16_t)(40 + from);
            spans[2 * y + 1] = (uint16_t)(40 + to);
        }
        cover_mask_spans(spans, 40, shown);
        struct span_rows rows;
        find_span_rows(spans, &rows);
        for (int y = 0; y < TILE && 40 >= rows.first && 48 <= rows.end; y++)
            assert(rows.even || ((uint8_t *)rows.pixels)[y] == ((uint8_t *)shown)[y]);
    }
    uint32_t wanted[2] = {0, 0};
    for (int i = 0; i < TILE * TILE; i++) {
        uint16_t *to = &plain[row * TILE + i / TILE][column * TILE + i % TILE];
        uint16_t own = ((uint16_t *)near)[i % TILE];
        if (!(shown[i / 32] >> i % 32 & 1) || own >= *to)
            continue;
        *to = own;
        wanted[i / 32] |= 1u << i % 32;
    }
    int full = *state == TILE_FULL || *state == TILE_LAYERS + LAYERS - 1;
    if (full) {
        cover_tiles_spread(state, depth);
        for (int i = 0; i < TILE * TILE; i++)
            if (wanted[i / 32] >> i % 32 & 1)
                depth[i] = ((uint16_t *)near)[i % TILE];
    } else {
        uint32_t left =
            cover_mask_visible(near, (struct layer *)depth, layers_of(*state), shown);
        assert(shown[0] == wanted[0] && shown[1] == wanted[1]);
        if (!left)
            return;
        if (*state == TILE_EMPTY && (shown[0] & shown[1]) != 0xffffffff)
            paint_tile(state);
        add_layer(state, (struct layer *)depth, near, shown);
    }
    for (int i = 0; i < TILE * TILE; i++)
        if (wanted[i / 32] >> i % 32 & 1)
            pixels[(row * TILE + i / TILE) * WIDTH + column * TILE + i % TILE] = COVER;
}

static void check_depths(void)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++)
            assert(cover_tiles_depth(x, y) == plain[y][x]);
    for (int y = 0; y < HEIGHT; y += TILE)
        for (int x = 0; x < WIDTH; x++) {
            int least = 1000 * (1 + any(5)), most = least + any(1500);
            struct depth_rows rows = cover_tiles_compare(x, y, least, most);
            for (int i = 0; i < TILE; i++) {
                assert((rows.nearer >> i & 1) == (plain[y + i][x] < least));
                assert((rows.further >> i & 1) == (plain[y + i][x] > most));
            }
        }
}

static void paint_pattern(uint16_t *to, int column, int row, int count)
{
    for (int i = 0; i < count; i++) {
        painted[row][column + i]++;
        for (int at = 0; at < TILE * TILE; at++)
            to[(row * TILE + at / TILE) * WIDTH + (column + i) * TILE + at % TILE] =
                GROUND;
    }
}

/* A column has the values of the quad that wrote them only. */
static void check_numbers(void)
{
    begin_quad();
    struct column *columns = now.columns;
    columns[3].near_of = columns[3].side_of = columns[3].texels_of = quad.number;
    for (int i = 0; i < 1000; i++) {
        begin_quad();
        assert(quad.number && columns[3].near_of != quad.number);
        assert(columns[3].side_of != quad.number &&
               columns[3].texels_of != quad.number);
    }
    in_quad = 0;
}

/* Without the memory the firmware clears and the GL keeps the depths. */
static void start_plain_frame(void)
{
    cleared = 0;
    clear_color(GL_ColorBufferBit, NULL);
    clear_depth(GL_DepthBufferBit, NULL);
    assert(cleared == 1 && !cover_tiles_has_depths() && !is_open);
    assert(!cover_tiles_paint_with(NULL));
    draw_list(0, NULL);
    draw_frame(0, NULL);
    cleared = 0;
}

int main(void)
{
    cover_tiles_rows_bound(1);
    for (int i = 0; i < 300; i++)
        begin_quad(); /* Now Playing */
    start_plain_frame();
    cover_tiles_set_memory(&memory);
    check_numbers();
    for (int frame_number = 0; frame_number < 60; frame_number++) {
        int own = frame_number & 1;
        start_frame();
        memset(painted, 0, sizeof painted);
        if (own)
            assert(cover_tiles_paint_with(paint_pattern));
        for (int i = any(8000); i; i--)
            cover_tile(any(TILES_ACROSS), any(TILES_DOWN));
        check_depths();
        if (frame_number % 3 == 1)
            smooth_center(SMOOTHING, NULL);
        if (frame_number % 3 == 2)
            smooth_side(SMOOTHING, 0, NULL);
        draw_list(0, NULL);
        assert(!cover_tiles_paint_with(paint_pattern));
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++) {
                assert(pixels[y * WIDTH + x] == (plain[y][x] == FAR ? GROUND : COVER));
                assert(painted[y / TILE][x / TILE] <= own);
            }
        for (int i = 0; i < 4000; i++) {
            int x = any(WIDTH), y = any(HEIGHT);
            plain[y][x] = any(2) ? plain[y][x ^ 1] : (uint16_t)rand();
            cover_tiles_set_depth(x, y, plain[y][x]);
        }
        check_depths();
        for (int row = 0; row < TILES_DOWN; row++)
            for (int column = 0; column < TILES_ACROSS; column++)
                cover_tiles_spread(&now.states[row * TILES_ACROSS + column],
                                   depths_at(column * TILE, row * TILE));
        check_depths();
        cover_tiles_drawing = 0;
        assert(!cover_tiles_has_depths());
    }
    assert(cleared == 1); /* the colour stayed the same */
    assert(smoothed == 40);
    RV_FIELD(context, GLContext_clear_color, int32_t) = 1;
    start_frame();
    assert(cleared == 2);
    RV_FIELD(surface, GameSurface_width, int32_t) = 480; /* TV out */
    clear_color(GL_ColorBufferBit, NULL);
    cover_tiles_drawing = 0;
    clear_depth(GL_DepthBufferBit, NULL);
    assert(cleared == 3 && !cover_tiles_has_depths());
    RV_FIELD(surface, GameSurface_width, int32_t) = WIDTH;
    cover_tiles_rows_bound(0);
    clear_color(GL_ColorBufferBit, NULL);
    clear_depth(GL_DepthBufferBit, NULL);
    assert(cleared == 4 && !cover_tiles_has_depths() && !is_open);
    cover_tiles_rows_bound(1);
    cover_tiles_set_memory(NULL);
    start_plain_frame();
    printf("cover tiles passed\n");
}
