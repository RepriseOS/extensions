/* SPDX-License-Identifier: GPL-3.0-only */

/* Cover Corners. The firmware draws a cover in space, and its reflection, as one
 * textured quad each. Its GL works through a quad in tiles of 8 by 8 pixels. For
 * each tile one function tests the depth and fills a mask, and another draws the
 * pixels of the mask. While a cover is drawn, both run behind the functions
 * below. They take the pixels outside the curve out of the mask of a tile that
 * reaches into a corner, and blend the pixels on the curve with what was there.
 *
 * In Cover Flow a cover turns over to the page with its tracks. The page is drawn
 * twice: for the picture on the back of the cover, and on the screen once the turn
 * is over. Both times the corners of its header are rounded, and the lower ones
 * lie below the screen. */

#include "cover_corners.h"
#include "corner.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "render.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "style.h"

enum {
    ROUNDED_RADIUS = 12,
    WHOLE = 65536, /* the side of a cover in s and t */
    MOSTLY = 192,  /* of 255 parts */
    TILE = 8,      /* the side of a tile */
    STEEP = 2500,  /* the steps of a cover seen from its side, in units of `fine` */
    FINE = 4,      /* a shift: 32 units to a pixel of the picture */
    COARSE = 6,    /* 8 units, so that the cubes of a large curve fit */
    FINE_REACH = 23 * 512, /* the largest curve in fine units */
    EASED_RADIUS = RVT_COVER_RADIUS_MAX - ROUND_STEPS,
    TURNED = 64,
    PAGE_REACH = 34, /* of the page's 256 pixels: its title stays clear */
};

const rv_text_id cover_corners_labels[CORNERS] = {
    RV_TEXT(theme), RV_TEXT(cover_corners, square), RV_TEXT(cover_corners, rounded)};
const rv_text_id cover_corners_captions[CORNERS] = {RV_TEXT(covers, use_theme_default),
                                                    RV_TEXT(cover_corners, places),
                                                    RV_TEXT(cover_corners, places)};

static int corners_choice; /* the setting */
static int32_t curve;      /* the radius in s and t, of the quad being drawn */

/* The corners of the quad being drawn. */
static enum { NONE, ALL_FOUR, TOP_TWO } rounding;

typedef uint32_t cover_all_fn(void *tile, void *varyings, uint8_t *mask);
typedef uint32_t cover_spans_fn(void *tile, void *varyings, const uint16_t *spans,
                                uint8_t *mask);
typedef void draw_fn(void *tile, int32_t *varyings, uint8_t *mask);

/* The tile functions of the quad, as the firmware picked them. */
static struct {
    void *tile;
    cover_all_fn *all;
    cover_spans_fn *spans;
    draw_fn *draw;
} apple;

struct depths {
    uint32_t rows[TILE]; /* two rows of a tile */
};
static struct depths depth_before[TILE / 2]; /* of the tile being drawn */
static const uint32_t EMPTY = 0xffffffff;    /* two pixels of the cleared buffer */

static struct {
    uint16_t *pixel, before;
    uint8_t part; /* of the cover, of 255 */
} edge[TILE * TILE];

int cover_corners_radius(void)
{
    if (corners_choice == CORNERS_THEME)
        return style_cover_radius();
    return corners_choice == CORNERS_ROUNDED ? ROUNDED_RADIUS : 0;
}

/* How many of ROUND_STEPS parts of the curve are a circle. An eased curve keeps its
 * corners at any reach. From EASED_RADIUS on it turns into a circle, up to a round
 * cover at half its side. */
int cover_corners_round(void)
{
    int past = cover_corners_radius() - EASED_RADIUS;
    return past > 0 ? past : 0;
}

int cover_corners_reach(void)
{
    int reach_px = (cover_corners_radius() * 71 + 25) / 50;
    return reach_px < COVER_SIDE / 2 ? reach_px : COVER_SIDE / 2;
}

/* The page's header is lower than the largest curve of a cover. */
static int page_reach(void)
{
    int reach_px = cover_corners_reach();
    return reach_px < PAGE_REACH ? reach_px : PAGE_REACH;
}

static void keep_depth(const void *tile)
{
    const struct depths *from = RV_FIELD(tile, GLTile_depth, const struct depths *);
    for (int i = 0; i < TILE / 2; i++)
        depth_before[i] = from[i];
}

/* Whether nothing was drawn in the tile before. */
static int was_empty(void)
{
    for (int i = 0; i < TILE / 2; i++)
        for (int j = 0; j < TILE; j++)
            if (depth_before[i].rows[j] != EMPTY)
                return 0;
    return 1;
}

/* GLTile_TestDepth keeps the bits of a row for the rows below it, but writes the
 * depth only of pixels that pass. A pixel with its old depth is behind a cover drawn
 * earlier: its bit goes. */
static void drop_hidden(const void *tile, uint8_t *mask)
{
    const uint16_t *depth = RV_FIELD(tile, GLTile_depth, const uint16_t *);
    const uint16_t *before = (const uint16_t *)depth_before;
    for (int y = 0; y < TILE; y++, depth += TILE, before += TILE)
        for (int x = 0; mask[y] >> x; x++)
            if (depth[x] == before[x])
                mask[y] &= (uint8_t)~(1u << x);
}

/* Each pixel left in the mask has its new depth. A cover drawn later and further back
 * shows in the corner once the old depth is back. */
static uint32_t cover_all(void *tile, void *varyings, uint8_t *mask)
{
    if (apple.all != GLTile_TestDepth)
        return apple.all(tile, varyings, mask);
    keep_depth(tile);
    uint32_t covered = apple.all(tile, varyings, mask);
    if (covered && !was_empty())
        drop_hidden(tile, mask);
    return covered;
}

static uint32_t cover_spans(void *tile, void *varyings, const uint16_t *spans,
                            uint8_t *mask)
{
    if (apple.spans == GLTile_TestDepthSpans)
        keep_depth(tile);
    return apple.spans(tile, varyings, spans, mask);
}

/* Whether a line from `a` to `b` in s or t comes within `reach` of 0 or of `end`;
 * without an `end` only of 0. */
static int near_end(int32_t a, int32_t b, int32_t reach, int32_t end)
{
    if (a < reach || b < reach)
        return 1;
    return end && (a > end - reach || b > end - reach);
}

static int32_t size(int32_t value)
{
    return value < 0 ? -value : value;
}

/* How far the cover is turned, up to TURNED: 0 where it faces the viewer. */
static int32_t turn;

/* A cover turns around its upright middle, so its sides lie at different depths. At
 * TURNED the upper edge of the middle cover in Cover Flow rises by about 4 pixels. */
static int32_t turn_of(const uint8_t *renderer)
{
    const int32_t *points = RV_FIELD(renderer + ArtworkRenderer_cover_points,
                                     GLVertexArray_data, const int32_t *);
    int32_t apart = size(points[2] - points[3 + 2]) >> 12; /* sixteenths of a unit */
    return apart < TURNED ? apart : TURNED;
}

/* A row of a tile, in units of `fine`. */
struct row {
    int32_t s_right, t_right, s_down, t_down; /* steps to the next pixel */
    int32_t clear; /* more than one pixel changes in `left` below */
};

static int circle;          /* cover_corners_round, 0 on the page */
static int fine;            /* the shift from s and t to the units of the curve */
static int32_t reach, cube; /* `curve` in units of `fine`, and its cube */

/* Above 0 inside the curve, below it outside. It falls with `x` and `y`. */
static int32_t to_curve(int32_t x, int32_t y)
{
    int32_t x2 = x * x, y2 = y * y, left = cube - x2 * x - y2 * y;
    if (!circle)
        return left;
    return left / ROUND_STEPS * (ROUND_STEPS - circle) +
           (reach * reach - x2 - y2) * reach / ROUND_STEPS * circle;
}

/* The part of a pixel inside the curve, of 255. `x` and `y` are its distances past
 * the start of the curve in units of `fine`, so that the cubes of a cover seen from
 * its side fit. `sign` is -1 where only one of the two grows with s or t. */
static int inside(const struct row *row, int32_t x, int32_t y, int sign)
{
    int32_t x2 = x * x, y2 = y * y, left = to_curve(x, y);
    if (left >= row->clear)
        return 255;
    if (left <= -row->clear)
        return 0;
    if (circle) {
        /* Two thirds, as the slope below is a third of the eased curve's. */
        x2 = (x2 * (ROUND_STEPS - circle) + reach * x / 3 * 2 * circle) / ROUND_STEPS;
        y2 = (y2 * (ROUND_STEPS - circle) + reach * y / 3 * 2 * circle) / ROUND_STEPS;
    }
    y2 *= sign;
    int32_t right = size(x2 * row->s_right + y2 * row->t_right);
    int32_t down = size(x2 * row->s_down + y2 * row->t_down);
    int32_t slope = right > down ? right + down / 8 * 3 : down + right / 8 * 3;
    slope = slope / 128 + 1;
    left = left / 3 * 2;
    if (left >= slope * 127)
        return 255;
    return left <= slope * -128 ? 0 : 128 + left / slope;
}

/* The value at a pixel of a cover seen from its side can lie far outside. */
static int32_t inside_cover(int32_t at)
{
    return at < 0 ? 0 : at > WHOLE ? WHOLE : at;
}

/* Whether a pixel is nearer to the `end` of s or t than to 0. */
static int in_far_half(int32_t at, int32_t end)
{
    return end && at >= WHOLE / 2;
}

/* How far a pixel lies past the start of the curve. Both ends mirror to the same
 * distance. */
static int32_t past_start(int32_t at, int32_t start, int32_t end)
{
    int far = in_far_half(at, end);
    at = inside_cover(at);
    return start - (far ? end - at : at);
}

static int32_t larger(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

/* The pixels of a tile in row `y`. The one closest to a corner of the cover and the
 * one furthest from it are ends of the row, each in s and in t. */
struct span {
    int32_t s, t, s_step, t_step;
    int32_t s_start, t_start; /* where the curve starts */
    int32_t far_s, far_t;     /* past the start, of the pixel closest to a corner */
    int32_t near_s, near_t;   /* of the other, 0 where the row crosses the middle */
    struct row row;
};

static void set_ends(int32_t at, int32_t step, int32_t start, int32_t end, int32_t *far,
                     int32_t *near)
{
    int32_t last = at + (TILE - 1) * step;
    int32_t a = past_start(at, start, end), b = past_start(last, start, end);
    *far = larger(a, b);
    *near = in_far_half(at, end) == in_far_half(last, end) ? a + b - *far : 0;
}

static void set_span(struct span *span, const int32_t *s, const int32_t *t,
                     int32_t t_end, int y)
{
    span->s = s[0] + y * s[1];
    span->t = t[0] + y * t[1];
    span->s_step = (s[2] + y * s[3] - span->s) / TILE;
    span->t_step = (t[2] + y * t[3] - span->t) / TILE;
    /* A cover that faces the viewer has a whole pixel at its upper and lower edge,
     * and its values are those of the pixel's far side. The edges of a turned cover
     * are steps: there the curve ends half a pixel outside. In between it moves. */
    int32_t half = size(t[1]) / 2;
    span->s_start = curve - size(span->s_step) / 2 * turn / TURNED;
    span->t_start = t_end ? curve + half - half * 2 * turn / TURNED : curve - half;
    set_ends(span->s, span->s_step, span->s_start, WHOLE, &span->far_s, &span->near_s);
    set_ends(span->t, span->t_step, span->t_start, t_end, &span->far_t, &span->near_t);
    struct row *row = &span->row;
    row->s_right = span->s_step >> fine;
    row->t_right = span->t_step >> fine;
    row->s_down = s[1] >> fine;
    row->t_down = t[1] >> fine;
    int32_t steps = size(row->s_right) + size(row->t_right) + size(row->s_down) +
                    size(row->t_down) + 1;
    row->clear = reach * reach * (steps < STEEP ? steps : STEEP) / 2 * 3;
}

/* Takes the pixels outside the curve out of the mask. Returns the number of pixels
 * on the curve, which are in `edge`. Both get their depth back, so that a cover
 * further back, drawn later, fills them. Pixels that are mostly inside keep the new
 * depth. */
static int cut(void *tile, const int32_t *s, const int32_t *t, int32_t t_end,
               uint8_t *mask)
{
    int count = 0, tested = apple.all == GLTile_TestDepth;
    uint16_t *pixels = RV_FIELD(tile, GLTile_color, uint16_t *);
    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    const uint16_t *before = (const uint16_t *)depth_before;
    int32_t stride = RV_FIELD(tile, GLTile_color_stride, int32_t);
    fine = curve > FINE_REACH ? COARSE : FINE;
    reach = curve >> fine;
    cube = reach * reach * reach;
    /* Most tiles of a cover with a large curve lie inside it. */
    struct span first, last;
    set_span(&first, s, t, t_end, 0);
    set_span(&last, s, t, t_end, TILE - 1);
    int32_t far_s = larger(first.far_s, last.far_s);
    int32_t far_t = larger(first.far_t, last.far_t);
    if (far_s <= 0 || far_t <= 0 ||
        to_curve(far_s >> fine, far_t >> fine) >=
            larger(first.row.clear, last.row.clear))
        return 0;
    for (int y = 0; y < TILE; y++, pixels += stride) {
        struct span span;
        set_span(&span, s, t, t_end, y);
        if (span.far_s <= 0 || span.far_t <= 0 ||
            to_curve(span.far_s >> fine, span.far_t >> fine) >= span.row.clear)
            continue;
        if (span.near_s > 0 && span.near_t > 0 &&
            to_curve(span.near_s >> fine, span.near_t >> fine) <= -span.row.clear) {
            for (int x = 0; tested && x < TILE; x++)
                if (mask[y] >> x & 1)
                    depth[y * TILE + x] = before[y * TILE + x];
            mask[y] = 0;
            continue;
        }
        int32_t s_at = span.s, t_at = span.t;
        for (int x = 0; x < TILE; x++, s_at += span.s_step, t_at += span.t_step) {
            if (!(mask[y] >> x & 1))
                continue;
            int32_t across = past_start(s_at, span.s_start, WHOLE);
            int32_t along = past_start(t_at, span.t_start, t_end);
            if (across <= 0 || along <= 0)
                continue;
            int part =
                inside(&span.row, across >> fine, along >> fine,
                       in_far_half(s_at, WHOLE) == in_far_half(t_at, t_end) ? 1 : -1);
            if (part == 255)
                continue;
            if (part) {
                edge[count].pixel = pixels + x;
                edge[count].before = pixels[x];
                edge[count++].part = (uint8_t)part;
                if (part >= MOSTLY)
                    continue;
            } else {
                mask[y] &= (uint8_t)~(1u << x);
            }
            if (tested)
                depth[y * TILE + x] = before[y * TILE + x];
        }
    }
    return count;
}

static void draw_tile(void *tile, int32_t *varyings, uint8_t *mask)
{
    const int32_t *s = &RV_FIELD(varyings, GLTileVaryings_s, int32_t);
    const int32_t *t = &RV_FIELD(varyings, GLTileVaryings_t, int32_t);
    int32_t half[4];
    int32_t t_end = WHOLE;
    int count = 0;
    if (rounding == TOP_TWO) { /* the picture is the lower half of the cover */
        for (int i = 0; i < 4; i++)
            half[i] = t[i] / 2;
        t = half;
        t_end = 0;
    }
    /* The sides of a cover are upright, so that s is the same in each row. */
    if (near_end(s[0], s[2], curve, WHOLE) &&
        (near_end(t[0], t[2], curve + t[1], t_end) ||
         near_end(t[0] + TILE * t[1], t[2] + TILE * t[3], curve + t[1], t_end)))
        count = cut(tile, s, t, t_end, mask);
    apple.draw(tile, varyings, mask);
    while (count--)
        *edge[count].pixel =
            mix565(*edge[count].pixel, edge[count].before, edge[count].part);
}

/* The firmware picks the tile functions at the start of a draw. */
static uint32_t begin_draw(void *tile, const void *next)
{
    uint32_t result = rv_hook_next(next, (uint32_t)tile, 0, 0, 0, 0, 0);
    if (rounding == NONE)
        return result;
    apple.tile = tile;
    apple.all = RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *);
    apple.spans = RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *);
    apple.draw = RV_FIELD(tile, GLTile_draw_function, draw_fn *);
    RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) = cover_all;
    RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) = cover_spans;
    RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_tile;
    return result;
}

/* The page on a cover's back has pixels half as large as the cover's. */
static int shows_back(const uint8_t *renderer)
{
    uint32_t back = RV_FIELD(renderer, ArtworkRenderer_back_texture, uint32_t);
    return back && back == RV_FIELD(renderer + ArtworkRenderer_cover_mesh,
                                    GLQuadMesh_texture, uint32_t);
}

static uint32_t draw_quad(uint32_t mesh, const uint8_t *renderer, const void *next,
                          int corners)
{
    curve = WHOLE / COVER_SIDE * cover_corners_reach();
    circle = cover_corners_round();
    turn = turn_of(renderer);
    if (shows_back(renderer)) {
        curve = WHOLE / COVER_SIDE * page_reach() / 2;
        circle = 0;
    }
    rounding = corners;
    uint32_t result = rv_hook_next(next, mesh, 0, 0, 0, 0, 0);
    rounding = NONE;
    if (apple.tile) {
        RV_FIELD(apple.tile, GLTile_cover_tile_function, cover_all_fn *) = apple.all;
        RV_FIELD(apple.tile, GLTile_cover_spans_function, cover_spans_fn *) =
            apple.spans;
        RV_FIELD(apple.tile, GLTile_draw_function, draw_fn *) = apple.draw;
        apple.tile = NULL;
    }
    return result;
}

static uint32_t draw_cover(uint32_t mesh, const void *next)
{
    return draw_quad(mesh, (const uint8_t *)mesh - ArtworkRenderer_cover_mesh, next,
                     ALL_FOUR);
}

/* Its picture starts where it meets the cover. The other end has faded. */
static uint32_t draw_reflection(uint32_t mesh, const void *next)
{
    return draw_quad(mesh, (const uint8_t *)mesh - ArtworkRenderer_reflection_mesh,
                     next, TOP_TWO);
}

/* The header of the page, on the page's picture or on the screen, both with 32 bits
 * to a pixel. The page's edge line runs around it. */
struct header {
    uint8_t *pixels; /* of the bitmap */
    uint32_t stride;
    int left, top, width; /* with the edge line */
    int32_t clip[4];      /* top, left, bottom, right */
};

static uint8_t *pixel_at(const struct header *at, int x, int y)
{
    return at->pixels + (uint32_t)(at->top + y) * at->stride +
           (uint32_t)(at->left + x) * 4;
}

/* Draws the corners in columns `first` to `last`: the line along the curve and the
 * header inside. Outside it the page's own picture, which starts with the header, gets
 * the background. The screen gets clear pixels: the covers and what was drawn behind
 * them are on the display layer below. Its colours are not multiplied by their alpha. */
static void round_header(const struct header *at, int first, int last)
{
    int width = at->width, reach_px = page_reach(), on_screen = at->top > 0;
    int32_t clip[4];
    memcpy(clip, at->clip, sizeof clip);
    /* The header's clip ends where the line starts. */
    clip[0] -= clip[0] == at->top + 1;
    clip[1] -= clip[1] == at->left + 1;
    clip[3] += clip[3] == at->left + width - 1;
    uint8_t background[4], line[4];
    render_background(background);
    memcpy(line, pixel_at(at, 0, reach_px + 1), sizeof line);
    for (int x = first; x < last; x++) {
        if ((x >= reach_px && x < width - reach_px) || at->left + x < clip[1] ||
            at->left + x >= clip[3])
            continue;
        for (int y = 0; y < reach_px; y++) {
            if (at->top + y < clip[0] || at->top + y >= clip[2])
                continue;
            unsigned page = eased_coverage(x, y, width, width, reach_px, 0);
            unsigned header = 0;
            if (y && x && x < width - 1)
                header =
                    eased_coverage(x - 1, y - 1, width - 2, width - 2, reach_px - 1, 0);
            uint8_t *pixel = pixel_at(at, x, y);
            unsigned outside = on_screen ? 0 : 255 - page;
            unsigned all = page + outside;
            for (int i = 0; all && i < 3; i++)
                pixel[i] = (uint8_t)((pixel[i] * header + line[i] * (page - header) +
                                      background[2 - i] * outside) /
                                     all);
            pixel[3] = (uint8_t)all;
        }
    }
}

/* The header is a row of tiles. Each is followed by the corners in its columns. */
static uint32_t draw_header(uint32_t context, uint32_t source, uint32_t source_rect,
                            uint32_t rect, const void *next, uint32_t alpha,
                            uint32_t flags)
{
    uint32_t view = rv_hook_added(next);
    uint32_t result =
        rv_hook_next(next, context, source, source_rect, rect, alpha, flags);
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    if ((RV_FIELD(view, View_id, uint32_t) & 0x7fffffff) !=
            RES_CoverFlow_Backside_AlbumInfo_Background ||
        RV_FIELD(bitmap, Bitmap_format, uint16_t) != BMapFormat_BGRA8888)
        return result;
    const int32_t *bounds = &RV_FIELD(view, View_bounds, int32_t);
    const int32_t *tile = (const int32_t *)rect;
    int inner = bounds[3] - bounds[1];
    struct header at = {
        .pixels = RV_FIELD(bitmap, Bitmap_pixels, uint8_t *),
        .stride = RV_FIELD(bitmap, Bitmap_stride, uint32_t),
        .left = RV_FIELD(context, GraphicsContext_origin_x, int32_t) - 1,
        .top = RV_FIELD(context, GraphicsContext_origin_y, int32_t) - 1,
        .width = inner + 2,
    };
    memcpy(at.clip, (const uint8_t *)context + GraphicsContext_clip_top,
           sizeof at.clip);
    round_header(&at, tile[1] ? tile[1] + 1 : 0,
                 tile[3] >= inner ? at.width : tile[3] + 1);
    return result;
}

static const struct rv_hook corner_hooks[] = {
    RV_HOOK_FILTER(RV_SITE_BitmapView_TileBlit_call, draw_header),
    RV_HOOK_FILTER(RV_SITE_BitmapView_Blit_call, draw_header),
    RV_HOOK_FILTER(RV_SITE_ArtworkRenderer_Draw_Cover_call, draw_cover),
    RV_HOOK_FILTER(RV_SITE_ArtworkRenderer_Draw_Reflection_call, draw_reflection),
    RV_HOOK_FILTER(RV_SITE_GLContext_BeginDraw_SelectFunctions_call, begin_draw),
};
static int corners_hooked;

void cover_corners_set(int choice)
{
    corners_choice = choice;
}

/* All hooks, or none. */
void cover_corners_follow(void)
{
    int wanted = cover_corners_radius() != 0;
    unsigned done = corners_hooked ? RV_COUNT(corner_hooks) : 0;
    while (wanted && done < RV_COUNT(corner_hooks) &&
           rv_hook_bind(self, &corner_hooks[done]) == RV_OK)
        done++;
    corners_hooked = wanted && done == RV_COUNT(corner_hooks);
    while (!corners_hooked && done)
        rv_hook_unbind(self, &corner_hooks[--done]);
}
