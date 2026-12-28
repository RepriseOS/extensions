/* SPDX-License-Identifier: GPL-3.0-only */

/* The grid canvas: covers from Cover Flow's artwork session downscaled into a
 * cache of the visible cells, the selected one lifted over its neighbours, a
 * caption strip on the Now Playing status bar's art, the stock scrollbar while
 * the grid scrolls, and Center opening the album as a card (card.c). The cache
 * and the session live from the first draw to the close, or until the grid has
 * sat two seconds under another screen. */

#include "card.h"
#include "geometry.h"
#include "paint.h"
#include "scale.h"
#include "shared.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_canvas.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_ui.h"
#include <stddef.h>

enum {
    CACHE_SLOTS = GRID_VISIBLE_COVERS,
    PLACEHOLDER =
        CACHE_SLOTS, /* Cover Flow's no-artwork cover, after the album slots */
    /* Downscales per draw, the new covers of a scroll by two rows; covers loaded
     * beyond it follow with the next. */
    SCALES_PER_DRAW = GRID_FULL_ROWS * GRID_COLUMNS,
    /* Rows of the lifted cover filtered per blit. */
    LIFT_STRIP = STRIP_PIXELS / GRID_LIFT_SIZE,
    /* Pixels the lifted cover's edge and shadow reach beyond it. */
    DECOR = GRID_EDGE + GRID_SHADOW + 1,
    /* The hairline inside each cover's edge: the text colour at 15 %, so a cover
     * stays distinct from a background of its own tone. */
    HAIRLINE_ALPHA = 38,
    CAPTION_INSET = 8,
    /* The bar's art is this tall; the grid shows GRID_CAPTION of it and the
     * rest falls below the screen. The caption is centred on the whole of it,
     * as the stock bar's title is. */
    CAPTION_ART_ROWS = 24,
    /* The caption rises with the title bar's drop when the grid settles:
     * 90 ms in three steps. */
    RISE_TICK_MS = 30,
    RISE_STEPS = 3,
    IDLE_MS = 2000,
    /* After the session starts or the grid scrolls, cells showing the
     * placeholder and the rows below are checked this often, this many times,
     * and once a second from then on: the session reports only one album of those
     * that share a cover. */
    POLL_MS = 100,
    POLL_TICKS = 30,
    /* The session can skip albums inside its window when the centre moves
     * fast, and loads them once it is centred again. Covers that make no
     * progress for this many checks get that. */
    STALL_TICKS = 5,
};

#define CAPTION_INK 0xffffffffu /* the status bar's title on its black art */

/* A downscaled cover as a BMap, keyed by artwork id (0: empty); the slots are
 * replaced least recently drawn first. */
struct cover_slot {
    uint32_t artwork, used;
    uint32_t bmap[RV_CANVAS_BMAP_BYTES(GRID_COVER, GRID_COVER) / 4];
};

static rv_extension_handle self;

static struct {
    struct grid_link *link;
    void *reference; /* retained by this grid until its final draw and close */
    struct cover_slot *cache;
    /* The caption's background: the bar's art over the background colour, as
     * RGB565 rows of the canvas's width. Apple takes 11 ms to draw the art, an
     * Indexed8 bitmap with alpha. */
    uint16_t *bar;
    uint32_t bar_sum;        /* checksum of the art in `bar` */
    rv_color bar_background; /* the colour under that art */
    void *session; /* Cover Flow's artwork session: its worker reads covers from disk */
    uint32_t clock;
    rv_color hairline; /* the text colour baked into the cache */
    int center;        /* the album the session is centred on */
    int width, height; /* the canvas, and the covers' area above the caption */
    int shown_height;  /* the covers' area while a card pushes the caption out */
    uint16_t late;     /* visible cells to redraw as a whole after this draw */
    uint16_t empty; /* visible cells with the placeholder on screen, in part or whole */
    uint16_t missing; /* those the session had no cover for at the last check */
    uint8_t placeholder_ready, poll_ticks, stall_ticks;
    uint8_t above;   /* the rows above wait for the visible and the next ones to load */
    uint8_t covered; /* another screen is above the grid */
    uint8_t pressed; /* Select went down on the grid */
    struct rv_timer *start_timer, *late_timer, *scrollbar_timer, *marquee_timer,
        *idle_timer, *poll_timer, *rise_timer;
    uint8_t rise; /* steps left: the caption sits rise / RISE_STEPS of its height low */
    uint32_t scrollbar_ms; /* since the last scroll */
    uint8_t scrollbar_alpha;
    char caption[256];
    int caption_width; /* -1 until measured */
    int marquee_offset, marquee_hold;
} grid;

static void *model(void)
{
    return grid.reference ? LibraryModelRef_Get(&grid.reference) : NULL;
}

static int count(void)
{
    return grid_album_count(model());
}

static uint32_t artwork_of(int index)
{
    uint8_t *browser = grid_browser(model());
    if (!browser || index < 0 || index >= count())
        return 0;
    const uint8_t *albums = RV_FIELD(browser, MediaBrowser_albums, const uint8_t *);
    return RV_FIELD(albums + index * AlbumGroup_bytes, AlbumGroup_artwork, uint32_t);
}

static void invalidate(int x, int y, int width, int height)
{
    struct rv_rect rect = {(int16_t)x, (int16_t)y, (int16_t)width, (int16_t)height};
    rv_ui_invalidate(self, &rect);
}

/* Redraws one visible cover, or with `lifted` the area it covers when
 * selected, edge and shadow included. */
static void invalidate_cover(int index, int lifted)
{
    int x, y;
    if (!grid_cell(index, grid.link->top, &x, &y))
        return;
    if (!grid.width) {
        rv_ui_invalidate(self, NULL);
        return;
    }
    if (!lifted) {
        invalidate(x, y, GRID_COVER, GRID_COVER);
        return;
    }
    grid_lift_origin(x, y, grid.width, grid.height, &x, &y);
    invalidate(x - DECOR, y - DECOR, GRID_LIFT_SIZE + 2 * DECOR,
               GRID_LIFT_SIZE + 2 * DECOR);
}

/* Artwork session */

static void late_fired(void *arg);
static void poll_tick(void *arg);
static void center_visible(void);

/* The session reports each cover its worker finishes through slot 2 of this
 * listener's vtable, on the UI task; the other slots are never called. The
 * index is the first album with that cover, so every empty cell is checked.
 * The check waits for the late-cell timer, which gathers the covers of a
 * turn. */
static void cover_loaded(void *listener, void *item, int index)
{
    (void)listener;
    (void)item;
    (void)index;
    if (grid.empty && !grid.late_timer && !grid.covered)
        grid.late_timer = rv_timer_start(self, 1, late_fired, NULL);
}

static const uintptr_t listener_vtable[3] = {0, 0, (uintptr_t)cover_loaded};
static const uintptr_t *const listener = listener_vtable;

/* Cover Flow's activation: listen, choose the 128 px format, follow the
 * current music query, centre on the first visible album (the window reaches
 * a few albums behind its centre and well past the visible rows ahead), then
 * start the worker. */
static void start_session(void *arg)
{
    (void)arg;
    grid.start_timer = NULL;
    void *block = rv_alloc(self, ArtworkSession_bytes);
    if (!block)
        return;
    grid.session = ArtworkSession_Construct(block, "CoverGrid");
    ArtworkSession_Attach(grid.session, (void *)&listener);
    ArtworkSession_SetFormat(grid.session, ArtworkFormat_Cover128);
    ArtworkSession_BindQuery(grid.session);
    center_visible();
    ArtworkSession_Start(grid.session);
    grid.poll_ticks = POLL_TICKS;
    rv_ui_invalidate(self, NULL);
}

static void release_session(void)
{
    rv_timer_stop(self, &grid.start_timer);
    if (grid.session) {
        ArtworkSession_Stop(grid.session);
        ArtworkSession_Destroy(grid.session);
        rv_free(self, grid.session);
    }
    grid.session = NULL;
}

/* The session's 128 px RGB565 pixels for an album once its worker has loaded
 * them; never waits. */
static const uint8_t *session_cover(int index)
{
    uint32_t image[ArtworkSessionImage_bytes / 4];
    uint8_t found = 0;
    if (!grid.session || index < 0)
        return NULL;
    ArtworkSession_GetImage(grid.session, image, index, &found, ArtworkFormat_Cover128);
    return found ? (const uint8_t *)image[ArtworkSessionImage_pixels / 4] : NULL;
}

/* Cover Flow's placeholder cover's pixels and row bytes, or NULL when the
 * resource is not the 128 px RGB565 bitmap expected. */
static const uint8_t *placeholder_source(uint32_t *row_bytes)
{
    const uint8_t *bmap = stock_bitmap(RES_CoverFlow_Proxy_Image);
    if (!bmap || *(const uint16_t *)(bmap + BMap_format) != BMapFormat_RGB565)
        return NULL;
    const int32_t *bounds = (const int32_t *)(bmap + BMap_bounds);
    *row_bytes = *(const uint16_t *)(bmap + BMap_stride);
    if (bounds[2] - bounds[0] != SCALE_SOURCE ||
        bounds[3] - bounds[1] != SCALE_SOURCE || *row_bytes < SCALE_SOURCE * 2)
        return NULL;
    return bmap + BMap_payload;
}

int grid_copy_cover(int index, uint8_t *out, int placeholder)
{
    uint32_t row_bytes = SCALE_SOURCE * 2;
    const uint8_t *pixels = session_cover(index);
    if (!pixels && placeholder)
        pixels = placeholder_source(&row_bytes);
    if (!pixels)
        return 0;
    for (int row = 0; row < SCALE_SOURCE; row++)
        memcpy(out + row * SCALE_SOURCE * 2, pixels + row * row_bytes,
               SCALE_SOURCE * 2);
    return 1;
}

/* Whether the session holds the covers of `rows` rows from the first visible one. */
static int rows_loaded(int rows)
{
    int first = grid.link->top * GRID_COLUMNS;
    for (int index = first; index < first + rows * GRID_COLUMNS; index++)
        if (artwork_of(index) && !session_cover(index))
            return 0;
    return 1;
}

/* Centres the session on the visible rows. An absolute centre puts these covers
 * first, where relative steps leave the worker on covers the grid has passed.
 * Moving back, it drops what the session holds. */
static void center_visible(void)
{
    grid.center = grid.link->top * GRID_COLUMNS;
    grid.above = 1;
    ArtworkSession_Center(grid.session, 1, grid.center);
}

/* Moves the session back to start at the rows above the visible ones.
 * Relative steps keep what it holds, and the last one, forward, has it load
 * from its start on. */
static void include_above(void)
{
    int center = grid_center(grid.link->top);
    grid.above = 0;
    if (center >= grid.center)
        return;
    ArtworkSession_Center(grid.session, 0, center - 1 - grid.center);
    ArtworkSession_Center(grid.session, 0, 1);
    grid.center = center;
}

/* Follows a scroll of the grid. */
static void follow_scroll(int up)
{
    if (!grid.session)
        return;
    int center = grid_center(grid.link->top);
    if (!rows_loaded(GRID_VISIBLE_ROWS)) {
        center_visible();
    } else if (up) {
        include_above();
    } else if (center > grid.center) {
        grid.center = center;
        ArtworkSession_Center(grid.session, 1, center);
    } else if (center < grid.center) {
        center_visible();
    }
}

/* Cache */

static void release_cache(void)
{
    rv_free(self, grid.cache);
    rv_free(self, grid.bar);
    grid.cache = NULL;
    grid.bar = NULL;
    grid.late = 0;
    grid.empty = 0;
}

static void empty_cache(void)
{
    for (unsigned int i = 0; i <= CACHE_SLOTS; i++)
        grid.cache[i].artwork = 0;
    grid.placeholder_ready = 0;
    grid.clock = 0;
}

/* `color` at alpha/255 over an RGB565 pixel. */
static uint16_t blend565(uint16_t pixel, rv_color color, uint32_t alpha)
{
    uint32_t r = (pixel >> 11) << 3 | pixel >> 13;
    uint32_t g = (pixel >> 5 & 0x3f) << 2 | (pixel >> 9 & 3);
    uint32_t b = (pixel & 0x1f) << 3 | (pixel >> 2 & 7);
    uint32_t over = 255 - alpha;
    r = (r * over + (color >> 16 & 0xff) * alpha + 127) / 255;
    g = (g * over + (color >> 8 & 0xff) * alpha + 127) / 255;
    b = (b * over + (color & 0xff) * alpha + 127) / 255;
    return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

/* A whole cover at grid size into a slot, with the hairline inside its edge. */
static void downscale(struct cover_slot *slot, const uint8_t *pixels,
                      uint32_t row_bytes)
{
    enum { PITCH = RV_CANVAS_BMAP_PITCH(GRID_COVER), LAST = GRID_COVER - 1 };

    uint16_t *out = rv_canvas_bmap(slot->bmap, GRID_COVER, GRID_COVER);
    struct scale scale;
    scale_init(&scale, GRID_COVER);
    for (int y = 0; y < GRID_COVER; y++)
        scale_row(out + y * PITCH, &scale, pixels, row_bytes, y, 0, GRID_COVER);
    for (int i = 0; i < GRID_COVER; i++) {
        out[i] = blend565(out[i], grid.hairline, HAIRLINE_ALPHA);
        out[LAST * PITCH + i] =
            blend565(out[LAST * PITCH + i], grid.hairline, HAIRLINE_ALPHA);
    }
    for (int y = 1; y < LAST; y++) {
        out[y * PITCH] = blend565(out[y * PITCH], grid.hairline, HAIRLINE_ALPHA);
        out[y * PITCH + LAST] =
            blend565(out[y * PITCH + LAST], grid.hairline, HAIRLINE_ALPHA);
    }
}

static struct cover_slot *placeholder(void)
{
    if (!grid.cache)
        return NULL;
    struct cover_slot *slot = &grid.cache[PLACEHOLDER];
    if (!grid.placeholder_ready) {
        uint32_t row_bytes;
        const uint8_t *pixels = placeholder_source(&row_bytes);
        if (!pixels)
            return NULL;
        downscale(slot, pixels, row_bytes);
        grid.placeholder_ready = 1;
    }
    return slot;
}

/* Marks the slots of the visible albums as used, so that the new covers of a
 * scroll replace those that left the screen. */
static void keep_visible(void)
{
    if (!grid.cache)
        return;
    for (int cell = 0; cell < GRID_VISIBLE_COVERS; cell++) {
        uint32_t artwork = artwork_of(grid.link->top * GRID_COLUMNS + cell);
        for (unsigned int i = 0; i < CACHE_SLOTS; i++)
            if (artwork && grid.cache[i].artwork == artwork)
                grid.cache[i].used = ++grid.clock;
    }
}

/* The album's slot, downscaling its cover while `budget` remains once the
 * session has it; NULL draws the placeholder, with `late` set when the cover
 * is there but the budget was spent. */
static struct cover_slot *cover(int index, int *budget, int *late)
{
    uint32_t artwork = artwork_of(index);
    if (!grid.cache || !artwork)
        return NULL;
    struct cover_slot *victim = &grid.cache[0];
    for (unsigned int i = 0; i < CACHE_SLOTS; i++) {
        struct cover_slot *slot = &grid.cache[i];
        if (slot->artwork == artwork) {
            slot->used = ++grid.clock;
            return slot;
        }
        if (!slot->artwork || (victim->artwork && slot->used < victim->used))
            victim = slot;
    }
    const uint8_t *pixels = session_cover(index);
    if (!pixels)
        return NULL;
    if (*budget <= 0) {
        *late = 1;
        return NULL;
    }
    (*budget)--;
    downscale(victim, pixels, SCALE_SOURCE * 2);
    victim->artwork = artwork;
    victim->used = ++grid.clock;
    return victim;
}

/* Timers */

/* Redraws the cells in `late`, and the empty ones whose cover the session
 * holds. Those count as filled from here on: a card may hide them from the
 * draw, and closing it redraws the grid. Returns the empty ones it lacks. */
static uint16_t refresh(uint16_t late)
{
    uint16_t missing = 0;
    for (int cell = 0; cell < GRID_VISIBLE_COVERS; cell++) {
        int index = grid.link->top * GRID_COLUMNS + cell;
        uint16_t bit = (uint16_t)(1u << cell);
        int loaded = (grid.empty & bit) && session_cover(index);
        if (loaded)
            grid.empty &= (uint16_t)~bit;
        if (loaded || (late & bit))
            invalidate_cover(index, index == grid.link->selected);
        if (grid.empty & bit)
            missing |= bit;
    }
    return missing;
}

static void poll_start(void)
{
    if ((grid.empty || grid.above) && grid.session && grid.poll_ticks &&
        !grid.poll_timer && !grid.covered)
        grid.poll_timer = rv_timer_repeat(self, POLL_MS, poll_tick, NULL);
}

/* Checks the empty cells. Progress starts the checks over, so a cover that
 * cannot load ends them and lets the disk rest. */
static void check_empty(void)
{
    uint16_t missing = refresh(0);
    if (missing != grid.missing) {
        grid.missing = missing;
        grid.stall_ticks = 0;
        grid.poll_ticks = POLL_TICKS;
        poll_start();
    } else if (missing && grid.session && grid.poll_ticks &&
               ++grid.stall_ticks >= STALL_TICKS) {
        grid.stall_ticks = 0;
        center_visible();
    }
}

/* Runs outside any frame. */
static void late_fired(void *arg)
{
    (void)arg;
    grid.late_timer = NULL;
    uint16_t late = grid.late;
    grid.late = 0;
    refresh(late);
}

static void poll_tick(void *arg)
{
    (void)arg;
    check_empty();
    if (grid.above && rows_loaded(GRID_VISIBLE_ROWS + GRID_FULL_ROWS))
        include_above();
    if ((!grid.empty && !grid.above) || !--grid.poll_ticks) {
        rv_timer_stop(self, &grid.poll_timer);
        /* A cover below the screen that cannot load does not hold these back. */
        if (grid.above && rows_loaded(GRID_VISIBLE_ROWS))
            include_above();
    }
}

static uint32_t grid_scrollbar_alpha(void)
{
    return grid.scrollbar_timer ? scrollbar_alpha(grid.scrollbar_ms) : 0;
}

static void scrollbar_tick(void *arg)
{
    (void)arg;
    grid.scrollbar_ms += SCROLLBAR_TICK_MS;
    uint32_t alpha = grid_scrollbar_alpha();
    if (alpha == grid.scrollbar_alpha)
        return;
    int width = scrollbar_width();
    invalidate(grid.width - width, 0, width, grid.height);
    if (!alpha)
        rv_timer_stop(self, &grid.scrollbar_timer);
}

static void scrollbar_show(void)
{
    grid.scrollbar_ms = 0;
    if (!grid.scrollbar_timer)
        grid.scrollbar_timer =
            rv_timer_repeat(self, SCROLLBAR_TICK_MS, scrollbar_tick, NULL);
}

/* A caption too long for the strip scrolls across it after a pause and
 * starts over after a gap; one that fits stands still. */
static void marquee_tick(void *arg)
{
    (void)arg;
    if (grid.marquee_hold) {
        grid.marquee_hold--;
        return;
    }
    if (++grid.marquee_offset >= grid.caption_width + MARQUEE_GAP) {
        grid.marquee_offset = 0;
        grid.marquee_hold = MARQUEE_HOLD_TICKS;
    }
    invalidate(0, grid.height, grid.width, GRID_CAPTION);
}

/* While another screen covers the grid, its covers are worth keeping for a
 * moment in case that screen is left at once, and not worth keeping after
 * that. */
static void idle_fired(void *arg)
{
    (void)arg;
    grid.idle_timer = NULL;
    release_cache();
    release_session();
}

/* Caption */

static uint32_t append(uint32_t length, const char *text)
{
    if (!text || length + 1 >= sizeof grid.caption)
        return length;
    return length +
           rv_copy_utf8(grid.caption + length, sizeof grid.caption - length, text);
}

/* Album and artist read like the stock Albums list: the name, then its
 * subtitle, joined by a dash (the title font has no middle dot). */
static void update_caption(void)
{
    _Alignas(uint32_t) uint8_t storage[NativeString_bytes];
    struct NativeString *string = (struct NativeString *)storage;
    void *library = model();
    int selected = grid.link->selected;
    uint32_t length = 0;
    grid.caption[0] = 0;
    if (library && selected < count()) {
        NativeString_InitEmpty(string);
        grid_album_name(grid_browser(library), selected, string);
        length = append(length, NativeString_GetUtf8(string));
        NativeString_Destroy(string);
        NativeString_InitEmpty(string);
        LibraryBrowser_CopyAlbumArtistSubtitle(library, selected, string);
        const char *artist = NativeString_GetUtf8(string);
        if (artist && *artist) {
            length = append(length, " - ");
            append(length, artist);
        }
        NativeString_Destroy(string);
    }
    grid.caption_width = -1;
    grid.marquee_offset = 0;
    grid.marquee_hold = MARQUEE_HOLD_TICKS;
    rv_timer_stop(self, &grid.marquee_timer);
    if (grid.width)
        invalidate(0, grid.height, grid.width, GRID_CAPTION);
}

/* Drawing */

/* Background in the margins and gaps around the covers; the covers and the
 * caption paint the rest. */
static void draw_gaps(const struct rv_rect *clip, rv_color background)
{
    int width = grid.width, height = grid.shown_height;
    if (meets(clip, 0, 0, width, GRID_MARGIN))
        fill(0, 0, width, GRID_MARGIN, background);
    for (int column = 0; column <= GRID_COLUMNS; column++) {
        int x = column ? GRID_MARGIN + column * GRID_PITCH - GRID_GAP : 0;
        int gap = !column ? GRID_MARGIN : column == GRID_COLUMNS ? width - x : GRID_GAP;
        if (meets(clip, x, GRID_MARGIN, gap, height - GRID_MARGIN))
            fill(x, GRID_MARGIN, gap, height - GRID_MARGIN, background);
    }
    for (int row = 0; row < GRID_VISIBLE_ROWS; row++) {
        int y = GRID_MARGIN + row * GRID_PITCH + GRID_COVER;
        int gap = height - y < GRID_GAP ? height - y : GRID_GAP;
        if (meets(clip, 0, y, width, gap))
            fill(0, y, width, gap, background);
    }
}

/* Records what a draw left in a cell whose picture is the rectangle. A draw
 * may paint only part of a cell, as the scrollbar's and a neighbour's do; a
 * cover that arrives in such a draw leaves the placeholder around that part,
 * so the whole cell is drawn once more. */
static void cell_drawn(int index, const struct rv_rect *clip, int x, int y, int width,
                       int height, int loaded)
{
    uint16_t bit = (uint16_t)(1u << (index - grid.link->top * GRID_COLUMNS));
    if (!loaded && artwork_of(index))
        grid.empty |= bit;
    else if (rect_inside(clip, x, y, width, height))
        grid.empty &= (uint16_t)~bit;
    else if (grid.empty & bit)
        grid.late |= bit;
}

/* The selected cover, lifted over its neighbours: its shadow, its edge in the
 * selection colour, then its art box-filtered strip by strip from the
 * session's 128 px cover or Cover Flow's placeholder. */
static void draw_lifted(const struct rv_rect *clip, int x, int y, rv_color tile)
{
    int edge = GRID_LIFT_SIZE + 2 * GRID_EDGE;
    grid_lift_origin(x, y, grid.width, grid.height, &x, &y);
    if (!meets(clip, x - DECOR, y - DECOR, GRID_LIFT_SIZE + 2 * DECOR,
               GRID_LIFT_SIZE + 2 * DECOR))
        return;
    shadow(x - GRID_EDGE, y - GRID_EDGE, edge, edge);
    frame(x - GRID_EDGE, y - GRID_EDGE, edge, edge, GRID_EDGE,
          rv_gfx_color(RV_COLOR_ROLE_HIGHLIGHT));
    uint32_t row_bytes = SCALE_SOURCE * 2;
    const uint8_t *source = session_cover(grid.link->selected);
    cell_drawn(grid.link->selected, clip, x, y, GRID_LIFT_SIZE, GRID_LIFT_SIZE,
               source != NULL);
    if (!source)
        source = placeholder_source(&row_bytes);
    if (!source) {
        fill(x, y, GRID_LIFT_SIZE, GRID_LIFT_SIZE, tile);
        return;
    }

    uint16_t filtered[GRID_LIFT_SIZE];
    struct scale scale;
    scale_init(&scale, GRID_LIFT_SIZE);
    for (int first = 0; first < GRID_LIFT_SIZE; first += LIFT_STRIP) {
        int rows =
            GRID_LIFT_SIZE - first < LIFT_STRIP ? GRID_LIFT_SIZE - first : LIFT_STRIP;
        if (!meets(clip, x, y + first, GRID_LIFT_SIZE, rows))
            continue;
        uint32_t *pixels = strip(GRID_LIFT_SIZE, rows);
        for (int row = 0; row < rows; row++) {
            scale_row(filtered, &scale, source, row_bytes, first + row, 0,
                      GRID_LIFT_SIZE);
            strip_fill(pixels + row * GRID_LIFT_SIZE, filtered, GRID_LIFT_SIZE, 256);
        }
        strip_draw(x, y + first, rows);
    }
}

/* Flush with the right edge over the covers. */
static void draw_scrollbar(const struct rv_rect *clip, int albums)
{
    uint32_t alpha = grid_scrollbar_alpha();
    grid.scrollbar_alpha = (uint8_t)alpha;
    if (!alpha)
        return;
    int y0, y1, caps = scrollbar_caps();
    if (caps &&
        grid_scrollbar_span(albums, grid.link->top, grid.height, caps - 3, &y0, &y1))
        scrollbar_thumb(clip, grid.width, y0, y1, (uint8_t)alpha);
}

/* The caption's background, composited when the art or the colour under it
 * changed. A theme switch rewrites the art at the same address, so a checksum
 * identifies it. An Indexed8 BMap's payload is a colour count, that many 0xAARRGGBB
 * colours, then rows of indices. NULL for any other art. */
static const uint16_t *caption_bar(const uint8_t *art, rv_color background)
{
    if (*(const uint16_t *)(art + BMap_format) != BMapFormat_Indexed8)
        return NULL;
    uint32_t stride = *(const uint16_t *)(art + BMap_stride);
    uint32_t payload = *(const uint32_t *)(art + BMap_payload_bytes);
    uint32_t colors = payload >= 4 ? *(const uint32_t *)(art + BMap_payload) : 0;
    if (!colors || colors > 256 || bmap_height(art) < GRID_CAPTION ||
        bmap_width(art) < grid.width || stride < (uint32_t)grid.width ||
        payload < 4 + 4 * colors + stride * GRID_CAPTION)
        return NULL;
    const uint32_t *words = (const uint32_t *)(art + BMap_payload);
    uint32_t sum = 0;
    for (uint32_t i = 0; i < (4 + 4 * colors + stride * GRID_CAPTION) / 4; i++)
        sum = (sum ^ words[i]) * 16777619u;
    if (grid.bar && grid.bar_sum == sum && grid.bar_background == background)
        return grid.bar;
    if (!grid.bar &&
        !(grid.bar = rv_alloc(self, (uint32_t)grid.width * GRID_CAPTION * 2)))
        return NULL;
    const uint32_t *palette = (const uint32_t *)(art + BMap_payload + 4);
    const uint8_t *indices = (const uint8_t *)(palette + colors);
    uint16_t under = blend565(0, background, 255), *out = grid.bar;
    for (int y = 0; y < GRID_CAPTION; y++, indices += stride)
        for (int x = 0; x < grid.width; x++) {
            uint32_t color = indices[x] < colors ? palette[indices[x]] : 0;
            *out++ = blend565(under, color & 0xffffff, color >> 24);
        }
    grid.bar_sum = sum;
    grid.bar_background = background;
    return grid.bar;
}

/* The status bar's art with the caption on it, centred when it fits. */
static void draw_caption(const struct rv_rect *clip, rv_color background)
{
    int y = grid.shown_height, width = grid.width;
    if (y >= grid.height + GRID_CAPTION || !meets(clip, 0, y, width, GRID_CAPTION))
        return;
    if (grid.rise) {
        int low = GRID_CAPTION * grid.rise / RISE_STEPS;
        fill(0, y, width, low, background);
        if (low == GRID_CAPTION)
            return;
        y += low;
    }
    /* The bar's art is translucent at its edges, as it is over the Now Playing
     * background, so it lies over the background or the covers show through. */
    const uint8_t *art = stock_bitmap(RES_StatusBarBlack_Background_Image);
    const uint16_t *bar = art ? caption_bar(art, background) : NULL;
    if (bar) {
        int most = STRIP_PIXELS / width;
        for (int first = 0; first < GRID_CAPTION; first += most) {
            int rows = GRID_CAPTION - first < most ? GRID_CAPTION - first : most;
            strip_fill(strip(width, rows), bar + first * width, width * rows, 256);
            strip_draw(0, y + first, rows);
        }
    } else {
        fill(0, y, width, GRID_CAPTION, background);
        if (art)
            rv_gfx_bmap_rows(0, y, art, GRID_CAPTION, 0);
    }
    if (!grid.caption[0])
        return;
    if (grid.caption_width < 0)
        grid.caption_width = rv_gfx_measure(RV_FONT_TITLE, grid.caption);
    int text_y = y + (CAPTION_ART_ROWS - rv_gfx_line_height(RV_FONT_TITLE)) / 2;
    if (grid.caption_width <= width - 2 * CAPTION_INSET) {
        rv_timer_stop(self, &grid.marquee_timer);
        rv_gfx_text((width - grid.caption_width) / 2, text_y, RV_FONT_TITLE,
                    CAPTION_INK, grid.caption);
        return;
    }
    int x = CAPTION_INSET - grid.marquee_offset;
    rv_gfx_text(x, text_y, RV_FONT_TITLE, CAPTION_INK, grid.caption);
    if (x + grid.caption_width + MARQUEE_GAP < width)
        rv_gfx_text(x + grid.caption_width + MARQUEE_GAP, text_y, RV_FONT_TITLE,
                    CAPTION_INK, grid.caption);
    if (!grid.marquee_timer && !grid.covered && !card_shown())
        grid.marquee_timer = rv_timer_repeat(self, MARQUEE_TICK_MS, marquee_tick, NULL);
}

/* A cover without the part behind the card. */
static void draw_around(const struct rv_rect *clip, int x, int y, const void *bmap,
                        int rows, uint32_t keep)
{
    struct rv_rect parts[4];
    int count = card_around(clip, parts);
    for (int i = 0; i < count; i++)
        draw_cover(&parts[i], x, y, bmap, GRID_COVER, rows, keep);
}

/* The covers' area: every cell but the selected one, which is lifted over the
 * others or leaves its cell empty while it is the card. */
static void draw_covers(const struct rv_rect *clip, rv_color background, rv_color tile)
{
    int card = card_shown();
    uint32_t keep = card_keep();
    draw_gaps(clip, background);
    int albums = count(), budget = SCALES_PER_DRAW;
    keep_visible();
    int lifted_x = -1, lifted_y = 0;
    for (int row = 0; row < GRID_VISIBLE_ROWS; row++) {
        int y = GRID_MARGIN + row * GRID_PITCH;
        int below = grid.shown_height - y;
        if (below <= 0)
            break;
        int side = below < GRID_COVER ? below : GRID_COVER;
        for (int column = 0; column < GRID_COLUMNS; column++) {
            int index = (grid.link->top + row) * GRID_COLUMNS + column;
            int x = GRID_MARGIN + column * GRID_PITCH;
            if (!card && index == grid.link->selected && index < albums) {
                lifted_x = x;
                lifted_y = y;
                continue;
            }
            if (!meets(clip, x, y, GRID_COVER, side) ||
                card_hides(x, y, GRID_COVER, side))
                continue;
            if (index >= albums || (card && index == card_album())) {
                fill(x, y, GRID_COVER, side, background);
                continue;
            }
            int pending = 0;
            struct cover_slot *slot = cover(index, &budget, &pending);
            if (pending)
                grid.late |= (uint16_t)(1u << (row * GRID_COLUMNS + column));
            /* No memory for the cache: the cell is a plain tile until a draw
             * gets the memory. */
            cell_drawn(index, clip, x, y, GRID_COVER, side, slot || !grid.cache);
            if (!slot)
                slot = placeholder();
            if (slot)
                draw_around(clip, x, y, slot->bmap, side, keep);
            else
                fill(x, y, GRID_COVER, side, tile);
        }
    }
    if (lifted_x >= 0)
        draw_lifted(clip, lifted_x, lifted_y, tile);
}

static void draw(const struct rv_context *ctx, int width, int height)
{
    const struct rv_rect *clip = rv_gfx_clip();
    rv_color background = rv_gfx_color(RV_COLOR_ROLE_BACKGROUND),
             text = rv_gfx_color(RV_COLOR_ROLE_TEXT);
    rv_color tile = rv_gfx_color(RV_COLOR_ROLE_FILL); /* an empty tile */
    grid.width = width;
    grid.height = height - GRID_CAPTION;
    grid.shown_height = grid.height + card_slid(GRID_CAPTION);
    /* A theme that changed the text colour changes the baked hairlines. */
    if (grid.cache && grid.hairline != text)
        empty_cache();
    grid.hairline = text;
    if (!grid.cache && !grid.covered &&
        (grid.cache = rv_alloc(self, (CACHE_SLOTS + 1) * sizeof *grid.cache))) {
        empty_cache();
        /* An earlier draw without the memory left plain tiles outside the clip. */
        if (!rect_inside(clip, 0, 0, width, grid.shown_height))
            grid.late = (1u << GRID_VISIBLE_COVERS) - 1;
    }

    card_prepare(clip);
    background = card_dimmed(background);
    if (!card_hides(clip->x, clip->y, clip->width, clip->height))
        draw_covers(clip, background, card_dimmed(tile));
    if (!card_shown())
        draw_scrollbar(clip, count());
    card_draw(clip);
    draw_caption(clip, rv_gfx_color(RV_COLOR_ROLE_BACKGROUND));
    if (grid.late && !grid.late_timer && !grid.covered)
        grid.late_timer = rv_timer_start(self, 1, late_fired, NULL);
    poll_start();

    /* Paint placeholders before starting the artwork worker. A departing
     * canvas can draw once more with its controller already cleared. */
    if (count() && ctx->controller && !grid.covered && !grid.session &&
        !grid.start_timer) {
        grid.start_timer = rv_timer_start(self, 1, start_session, NULL);
        if (!grid.start_timer)
            start_session(NULL);
    }
}

/* Input */

/* Selects the album on the shared browser, as the stock Albums list does, and
 * opens its card from the lifted cover. */
static void open_album(void)
{
    struct grid_link *link = grid.link;
    void *browser = grid_browser(model());
    int x, y;
    if (!browser || !grid.width || link->selected >= count() ||
        !grid_cell(link->selected, link->top, &x, &y) ||
        MediaBrowser_SelectAlbumIndex(browser, link->selected))
        return;
    grid_lift_origin(x, y, grid.width, grid.height, &x, &y);
    card_open(self, model(), link->selected, x, y, grid.width,
              grid.height + GRID_CAPTION);
    if (!card_shown())
        return;
    rv_timer_stop(self, &grid.scrollbar_timer);
    rv_timer_stop(self, &grid.marquee_timer);
}

/* The songs of the open card. */
static const struct rv_media_selection *card_songs(void)
{
    static struct rv_media_selection songs;
    int result =
        rv_media_selection_model(self, RV_MEDIA_LIST_SONGS, &grid.reference, &songs);
    return result == RV_OK ? &songs : NULL;
}

/* The song menu of the card's track, titled as the album's own list is. */
static void open_menu(void)
{
    uint32_t text[NativeString_bytes / 4];
    struct NativeString *name = (struct NativeString *)text;
    NativeString_InitEmpty(name);
    grid_album_name(grid_browser(model()), card_album(), name);
    rv_media_menu_open(self, card_songs(), (uint32_t)card_track(),
                       NativeString_GetUtf8(name));
    NativeString_Destroy(name);
}

static int card_event(const struct rv_input *in)
{
    switch (card_input(in)) {
    case CARD_IGNORED:
        return 0;
    case CARD_PLAY:
        rv_media_row_select(self, card_songs(), (uint32_t)card_track());
        break;
    case CARD_MENU:
        open_menu();
        break;
    case CARD_CONSUMED:
        break;
    }
    return 1;
}

static int input(const struct rv_context *ctx, const struct rv_input *in)
{
    (void)ctx;
    struct grid_link *link = grid.link;
    if (card_shown())
        return card_event(in);
    if (in->kind == RV_INPUT_KIND_WHEEL) {
        int albums = count();
        if (!albums)
            return 1;
        int next = rv_clamp(link->selected + in->delta, 0, albums - 1);
        if (next == link->selected)
            return 1;
        int previous = link->selected;
        link->selected = next;
        int top = grid_top_row(link->top, next);
        if (top != link->top) {
            int up = top < link->top;
            link->top = top;
            follow_scroll(up);
            grid.empty = 0;
            grid.late = 0;
            grid.missing = 0;
            grid.stall_ticks = 0;
            grid.poll_ticks = POLL_TICKS;
            scrollbar_show();
            rv_ui_invalidate(self, NULL);
        } else {
            /* Only the two lifted areas change. */
            invalidate_cover(previous, 1);
            invalidate_cover(next, 1);
        }
        update_caption();
        return 1;
    }
    if (in->kind == RV_INPUT_KIND_PRESS) {
        grid.pressed = in->button == RV_BUTTON_CENTER;
        return grid.pressed;
    }
    if (in->kind == RV_INPUT_KIND_RELEASE && in->button == RV_BUTTON_CENTER) {
        if (grid.pressed)
            open_album();
        grid.pressed = 0;
        return 1;
    }
    return in->kind == RV_INPUT_KIND_HOLD;
}

static void opened(const struct rv_context *ctx)
{
    memset(&grid, 0, sizeof grid);
    grid.link = ctx->arg;
    LibraryModelRef_InitCopy(&grid.reference, &grid.link->pending_reference);
    grid.caption_width = -1;
    grid.rise = RISE_STEPS; /* below the screen until the grid settles */
    update_caption();
}

static void rise_tick(void *arg)
{
    (void)arg;
    if (!--grid.rise)
        rv_timer_stop(self, &grid.rise_timer);
    invalidate(0, grid.height, grid.width, GRID_CAPTION);
}

/* The title bar starts to drop in. */
static void settled(const struct rv_context *ctx)
{
    (void)ctx;
    if (grid.rise && !grid.rise_timer)
        grid.rise_timer = rv_timer_repeat(self, RISE_TICK_MS, rise_tick, NULL);
}

static void stop_animations(void)
{
    rv_timer_stop(self, &grid.start_timer);
    rv_timer_stop(self, &grid.late_timer);
    rv_timer_stop(self, &grid.scrollbar_timer);
    rv_timer_stop(self, &grid.marquee_timer);
    rv_timer_stop(self, &grid.rise_timer);
    rv_timer_stop(self, &grid.poll_timer);
}

/* The animations and a pending session start stop, with the caption risen. A
 * draw starts none of them until the grid shows again. */
static void covered(const struct rv_context *ctx)
{
    (void)ctx;
    card_covered();
    grid.covered = 1;
    grid.rise = 0;
    stop_animations();
    if (!grid.idle_timer)
        grid.idle_timer = rv_timer_start(self, IDLE_MS, idle_fired, NULL);
}

/* The draw that follows starts the session again when it was released. */
static void uncovered(const struct rv_context *ctx)
{
    (void)ctx;
    grid.covered = 0;
    card_uncovered();
    rv_timer_stop(self, &grid.idle_timer);
    grid.poll_ticks = POLL_TICKS;
    rv_ui_invalidate(self, NULL);
}

/* The grid may draw until `released`. Those draws start no timer. */
static void closed(const struct rv_context *ctx)
{
    (void)ctx;
    card_covered();
    grid.covered = 1;
    stop_animations();
}

static void release_grid(void)
{
    card_release();
    rv_timer_stop(self, &grid.late_timer);
    rv_timer_stop(self, &grid.scrollbar_timer);
    rv_timer_stop(self, &grid.marquee_timer);
    rv_timer_stop(self, &grid.idle_timer);
    rv_timer_stop(self, &grid.poll_timer);
    rv_timer_stop(self, &grid.rise_timer);
    release_session();
    release_cache();
    if (grid.reference)
        LibraryModelRef_Release(&grid.reference);
    grid.reference = NULL;
}

static void released(const struct rv_context *ctx)
{
    (void)ctx;
    release_grid();
}

static void tick(const struct rv_context *ctx, uint32_t elapsed_ms)
{
    (void)ctx;
    (void)elapsed_ms;
    card_tick();
    check_empty();
}

static const struct rv_screen screens[] = {
    RV_SCREEN_CANVAS("grid", RV_TEXT(cover_grid), draw, input,
                     .transition = RV_TRANSITION_REVEAL, .opened = opened,
                     .settled = settled, .closed = closed, .released = released,
                     .canvas.covered = covered, .canvas.uncovered = uncovered,
                     .canvas.tick = tick, .canvas.tick_ms = 1000),
};

/* An unload while the grid is open, as after disk mode, gets no released: the
 * worker still reads into the session. */
RV_DESCRIPTOR(module, RV_SCREENS(screens), .unload = release_grid);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
