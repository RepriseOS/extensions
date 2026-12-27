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
#include "../shared/cover_curve.h"
#include "../shared/cover_ground.h"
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
    PICTURE_WIDTH = 320,
    STEEP = 2500, /* the steps of a cover seen from its side, in units of `fine` */
    FINE = 4,     /* a shift: 32 units to a pixel of the picture */
    COARSE = 6,   /* 8 units, so that the cubes of a large curve fit */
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

static struct cover_quad quad;

struct depths {
    uint32_t rows[TILE]; /* two rows of a tile */
};
static struct depths depth_before[TILE / 2]; /* of the tile being drawn */
static const uint32_t EMPTY = 0xffffffff;    /* two pixels of the cleared buffer */

static struct {
    uint16_t *pixel, before;
    uint16_t depth; /* of the cover */
    uint8_t part;   /* of the cover, of 255 */
    uint8_t place;  /* in the tile */
} edge[TILE * TILE];

/* The pixels on the curves of all covers in Cover Flow. The firmware draws the middle
 * cover first and those further back later. These pixels keep what was there, so that
 * the covers behind fill them, and get their colour once all covers are drawn. */
struct late {
    uint32_t x : 9, y : 8, part : 8;
    uint16_t color, depth;
};

enum { LATE = 2560 };     /* a screen full of round covers has up to 2116 */
static struct late *late; /* NULL while the corners are square, or without memory */
static int late_count, collecting;
static const uint8_t *late_surface;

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

static void copy_depth(struct depths *to, const struct depths *from)
{
    for (int i = 0; i < TILE / 2; i++)
        to[i] = from[i];
}

static void keep_depth(const void *tile)
{
    copy_depth(depth_before, RV_FIELD(tile, GLTile_depth, const struct depths *));
}

/* GLTile_TestDepth keeps the bits of a row for the rows below it, but writes the
 * depth only of pixels that pass. A pixel with its old depth is behind a cover drawn
 * earlier: its bit goes. A row where nothing was drawn before has no such pixel. */
#ifdef __arm__
__attribute__((optimize("O2", "unroll-loops")))
#endif
static void drop_hidden(const void *tile, uint8_t *mask)
{
    const uint16_t *depth = RV_FIELD(tile, GLTile_depth, const uint16_t *);
    for (int y = 0; y < TILE; y++, depth += TILE) {
        const uint32_t *row = depth_before[y / 2].rows + y % 2 * (TILE / 2);
        if ((row[0] & row[1] & row[2] & row[3]) == EMPTY)
            continue;
        /* Test both halves of a word against the saved row. Only the
         * depth changes count, even if an earlier row set the mask bit. */
        unsigned bits = mask[y];
        typedef uint32_t __attribute__((may_alias)) word;
        const word *after = (const word *)depth;
        for (int i = 0; i < TILE / 2; i++) {
            uint32_t changed = row[i] ^ after[i];
            if (!(changed & 0xffff))
                bits &= ~(1u << (2 * i));
            if (!(changed >> 16))
                bits &= ~(2u << (2 * i));
        }
        mask[y] = (uint8_t)bits;
    }
}

/* Each pixel left in the mask has its new depth. A cover drawn later and further back
 * shows in the corner once the old depth is back. */
static uint32_t cover_all(void *tile, void *varyings, uint8_t *mask)
{
    if (apple.all != GLTile_TestDepth)
        return apple.all(tile, varyings, mask);
    keep_depth(tile);
    uint32_t covered = apple.all(tile, varyings, mask);
    if (covered)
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

static inline int32_t size(int32_t value)
{
    return value < 0 ? -value : value;
}

static inline int32_t larger(int32_t a, int32_t b)
{
    return a > b ? a : b;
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

/* Where the curve starts in s and in t, for the steps to the next pixel. A cover that
 * faces the viewer has a whole pixel at its upper and lower edge, and its values are
 * those of the pixel's far side. The edges of a turned cover are steps: there the
 * curve ends half a pixel outside. In between it moves. */
static int32_t start_across(int32_t step)
{
    return curve - size(step) / 2 * turn / TURNED;
}

static int32_t start_along(int32_t step, int32_t t_end)
{
    int32_t half = size(step) / 2;
    return t_end ? curve + half - half * 2 * turn / TURNED : curve - half;
}

static int turned_over; /* the page on the back of the cover shows */

/* The curve of the quad in units of `fine`, small enough for its cube. */
struct form {
    int fine;            /* the shift from s and t to these units */
    int32_t reach, cube; /* `curve` and its cube */
    int circle;          /* cover_corners_round, 0 on the page */
    int bound_step;      /* and the bounds, see below */
    const int16_t *reaches;
};
static struct form form;

static void set_curve(void)
{
    form.fine = curve > FINE_REACH ? COARSE : FINE;
    form.reach = curve >> form.fine;
    form.cube = form.reach * form.reach * form.reach;
}

/* The curve of the covers and that of the page on their back. */
static struct drops {
    int32_t curve;
    int circle;
    uint16_t rows[COVER_CURVE_POINTS];
} drops[2];

static const uint16_t *drops_last; /* NULL for square corners */

/* As `to_curve` below, at 1/65536 of the side. */
static int inside_curve(int64_t x, int64_t y)
{
    int64_t side = curve;
    int64_t eased = side * side * side - x * x * x - y * y * y;
    int64_t round = side * (side * side - x * x - y * y);
    return eased * (ROUND_STEPS - form.circle) + round * form.circle >= 0;
}

static void find_drops(struct drops *of)
{
    if (of->curve == curve && of->circle == form.circle)
        return;
    of->curve = curve;
    of->circle = form.circle;
    int32_t y = 0; /* past the start of the curve: more at each step to the middle */
    for (int i = 0; i < COVER_CURVE_POINTS; i++) {
        int32_t x = curve - i * (WHOLE / COVER_CURVE_SIDE);
        for (int32_t step = WHOLE / 4; step; step /= 2)
            while (y + step <= curve && (x <= 0 || inside_curve(x, y + step)))
                y += step;
        of->rows[i] = (uint16_t)(curve - y);
    }
}

/* Above 0 inside the curve, below it outside. It falls with `x` and `y`, the
 * distances past the start of the curve. */
static inline int32_t to_curve(const struct form *form, int32_t x, int32_t y)
{
    int32_t x2 = x * x, y2 = y * y, left = form->cube - x2 * x - y2 * y;
    if (!form->circle)
        return left;
    left = form->circle == ROUND_STEPS
               ? 0
               : left / ROUND_STEPS * (ROUND_STEPS - form->circle);
    return left + (form->reach * form->reach - x2 - y2) * form->reach / ROUND_STEPS *
                      form->circle;
}

/* How far past its start in s the curve reaches, for each 1 << bound_step units past
 * its start in t, and the other way round. It falls. A step is at most a quarter of a
 * pixel of the picture. */
enum {
    FINE_STEP = 2,
    COARSE_STEP = 1,
    BOUNDS = (WHOLE / 2 >> COARSE >> COARSE_STEP) + 2
};

static struct bounds {
    int32_t curve;
    int circle;
    int16_t at[BOUNDS];
} bounds[2]; /* of the covers, and of the page on their back */

static void find_bounds(struct bounds *of)
{
    form.reaches = of->at;
    form.bound_step = form.fine == COARSE ? COARSE_STEP : FINE_STEP;
    if (of->curve == curve && of->circle == form.circle)
        return;
    of->curve = curve;
    of->circle = form.circle;
    int32_t x = form.reach;
    for (int i = 0; i < BOUNDS; i++) {
        int32_t y = i << form.bound_step;
        while (x >= 0 && (y > form.reach || to_curve(&form, x, y) < 0))
            x--;
        of->at[i] = (int16_t)x; /* -1 past the end of the curve */
    }
}

/* s or t along a row of a tile, from `middle` on. A pixel at the value `at` lies
 * |at| + bias past the start of the curve, on either side of the middle, and `most`
 * beyond an edge of the cover. */
struct line {
    int32_t middle, bias, most;
    int32_t at, step;  /* the left pixel, and from pixel to pixel */
    int32_t far, near; /* the most and the least a pixel lies past the start. In a row
                        * across the middle near is 0. */
};

/* `start` is where the curve starts. Without a far `end` no pixel gets to the
 * middle. */
static void set_start(struct line *line, int32_t start, int32_t end)
{
    line->middle = end ? WHOLE / 2 : WHOLE * 256;
    line->bias = start - line->middle;
    line->most = start;
}

static inline int32_t past_start(const struct line *line, int32_t at)
{
    int32_t past = size(at) + line->bias;
    return past > line->most ? line->most : past;
}

/* The values at the left and at the right edge of a row. */
static void set_line(struct line *line, int32_t left, int32_t right)
{
    line->at = left - line->middle;
    line->step = (right - left) / TILE;
    int32_t last = line->at + (TILE - 1) * line->step;
    int32_t a = past_start(line, line->at), b = past_start(line, last);
    line->far = larger(a, b);
    line->near = (line->at ^ last) >= 0 ? a + b - line->far : 0;
}

/* The steps of s and t down a pixel. */
struct steps {
    int32_t s, t;
};

/* `to_curve` changes by less than this across a pixel. */
static inline int32_t clear_of(const struct form *form, int32_t s_step, int32_t t_step,
                               const struct steps *down)
{
    int32_t steps = size(s_step >> form->fine) + size(t_step >> form->fine) +
                    size(down->s) + size(down->t) + 1;
    return form->reach * form->reach * (steps < STEEP ? steps : STEEP) / 2 * 3;
}

/* The size of a pixel in s and in t. */
struct pixel_size {
    int32_t s, t;
};

/* A pixel up to this far past the start in s is whole, where no pixel lies more than
 * `far` past the start in t. The curve bends outwards: half a pixel is enough. */
static inline int32_t whole_until(const struct form *form,
                                  const struct pixel_size *pixel, int32_t far)
{
    int32_t y = far + pixel->t / 2 + (1 << form->fine);
    int32_t i =
        y <= 0 ? 0
               : ((y >> form->fine) + (1 << form->bound_step) - 1) >> form->bound_step;
    if (i >= BOUNDS)
        return 0;
    return form->reaches[i] * (1 << form->fine) - pixel->s / 2 - (1 << form->fine);
}

/* A pixel this far past the start in s lies outside, where no pixel lies less than
 * `near` past the start in t. */
static inline int32_t outside_from(const struct form *form,
                                   const struct pixel_size *pixel, int32_t near)
{
    int32_t y = near - pixel->t - (1 << form->fine);
    int32_t x =
        y <= 0 ? form->reach : form->reaches[y >> form->fine >> form->bound_step];
    return x * (1 << form->fine) + pixel->s + (1 << form->fine);
}

/* The part of a pixel inside the curve, of 255, from its `left` of `to_curve`.
 * `sign` is -1 where only one of `x` and `y` grows with s or t. */
static int part_inside(const struct form *form, int32_t left, int32_t x, int32_t y,
                       int sign, int32_t s_right, int32_t t_right,
                       const struct steps *down_steps)
{
    int32_t x2 = x * x, y2 = y * y;
    if (form->circle) {
        /* Two thirds, as the slope below is a third of the eased curve's. */
        x2 = (x2 * (ROUND_STEPS - form->circle) +
              form->reach * x / 3 * 2 * form->circle) /
             ROUND_STEPS;
        y2 = (y2 * (ROUND_STEPS - form->circle) +
              form->reach * y / 3 * 2 * form->circle) /
             ROUND_STEPS;
    }
    y2 *= sign;
    int32_t right = size(x2 * s_right + y2 * t_right);
    int32_t down = size(x2 * down_steps->s + y2 * down_steps->t);
    int32_t slope = right > down ? right + down / 8 * 3 : down + right / 8 * 3;
    slope = slope / 128 + 1;
    left = left / 3 * 2;
    if (left >= slope * 127)
        return 255;
    return left <= slope * -128 ? 0 : 128 + left / slope;
}

static int edges; /* in `edge`, of the tile being drawn */

static uint16_t *surface_depth(const uint8_t *surface, unsigned x, unsigned y)
{
    unsigned width = RV_FIELD(surface, GameSurface_width, uint32_t);
    return RV_FIELD(surface, GameSurface_depth, uint16_t *) + width * (y & ~7u) +
           TILE * ((x & ~7u) + (y & 7)) + (x & 7);
}

/* Takes over the pixels in `edge`. Returns 0 where they have to blend at once. */
static int keep_for_later(void *tile)
{
    if (!edges)
        return 1;
    if (!collecting || apple.all != GLTile_TestDepth || late_count + edges > LATE)
        return 0;
    late_surface = RV_FIELD(tile, GLTile_surface, const uint8_t *);
    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    const uint16_t *before = (const uint16_t *)depth_before;
    uint32_t start = (uint32_t)(RV_FIELD(tile, GLTile_color, uint16_t *) -
                                RV_FIELD(late_surface, GameSurface_pixels, uint16_t *));
    uint32_t width = RV_FIELD(late_surface, GameSurface_width, uint32_t);
    uint32_t top = start / width, left = start - top * width;
    for (int i = 0; i < edges; i++) {
        unsigned place = edge[i].place;
        late[late_count++] = (struct late){.x = left + place % TILE,
                                           .y = top + place / TILE,
                                           .part = edge[i].part,
                                           .color = *edge[i].pixel,
                                           .depth = edge[i].depth};
        *edge[i].pixel = edge[i].before;
        depth[place] = before[place];
    }
    return 1;
}

/* From the last cover drawn, which lies far back, to the first. */
void cover_corners_blend(void)
{
    if (!late_count)
        return;
    uint16_t *pixels = RV_FIELD(late_surface, GameSurface_pixels, uint16_t *);
    uint32_t width = RV_FIELD(late_surface, GameSurface_width, uint32_t);
    const struct cover_ground_service *tiles =
        (rv_extension_service)(COVER_GROUND_EXTENSION);
    if (tiles && (tiles->id != COVER_GROUND_ID || !tiles->has_depths()))
        tiles = NULL;
    while (late_count) {
        struct late at = late[--late_count];
        uint16_t *depth = surface_depth(late_surface, at.x, at.y);
        if ((tiles ? tiles->depth(at.x, at.y) : *depth) < at.depth)
            continue; /* a nearer cover was drawn over it */
        uint16_t *pixel = pixels + width * at.y + at.x;
        *pixel = mix565(at.color, *pixel, at.part);
        if (at.part < MOSTLY)
            continue;
        if (tiles)
            tiles->set_depth(at.x, at.y, at.depth);
        else
            *depth = at.depth;
    }
}

static uint32_t draw_list(uint32_t list, const void *next)
{
    collecting = late != NULL;
    uint32_t result = rv_hook_next(next, list, 0, 0, 0, 0, 0);
    collecting = 0;
    cover_corners_blend();
    return result;
}

/* The least and the largest distance from 0 in a tile with these values in its corners.
 * It is 0 where the tile reaches across. */
static inline void find_ends(int32_t a, int32_t b, int32_t c, int32_t d, int32_t *near,
                             int32_t *far)
{
    int32_t least = a < b ? a : b, most = larger(a, b);
    least = c < least ? c : least;
    most = larger(most, c);
    least = d < least ? d : least;
    most = larger(most, d);
    *far = larger(-least, most);
    *near = least > 0 ? least : most < 0 ? -most : 0;
}

/* Takes the pixels outside the curve out of the bits of a row and lists those on it
 * in `edge`. Returns the bits of the pixels that keep the new depth. */
static unsigned cut_row(const struct line *across, const struct line *along,
                        const struct steps *down, const struct pixel_size *pixel,
                        uint8_t *mask, uint16_t *pixels)
{
    unsigned bits = *mask, keep = bits;
    int32_t whole = larger(whole_until(&form, pixel, along->far), 0);
    if (across->far <= whole)
        return keep;
    int32_t outside = outside_from(&form, pixel, along->near);
    if (across->near >= outside) {
        *mask = 0;
        return 0;
    }
    const int32_t s_step = across->step, t_step = along->step;
    int32_t s = across->at, clear = -1;
    unsigned out = 0;
    for (int i = 0; bits >> i; i++, s += s_step) {
        int32_t x = past_start(across, s);
        if (x <= whole || !(bits >> i & 1))
            continue;
        if (x >= outside) {
            out |= 1u << i;
            continue;
        }
        int32_t t = along->at + i * t_step, y = past_start(along, t);
        if (y <= 0)
            continue;
        x >>= form.fine;
        y >>= form.fine;
        if (clear < 0)
            clear = clear_of(&form, s_step, t_step, down);
        int32_t left = to_curve(&form, x, y);
        if (left >= clear)
            continue;
        int part = 0;
        if (left > -clear)
            part = part_inside(&form, left, x, y, (s ^ t) >= 0 ? 1 : -1,
                               s_step >> form.fine, t_step >> form.fine, down);
        if (part == 255)
            continue;
        if (!part) {
            out |= 1u << i;
            continue;
        }
        edge[edges].pixel = pixels + i;
        edge[edges].before = pixels[i];
        edge[edges++].part = (uint8_t)part;
        if (part < MOSTLY)
            keep &= ~(1u << i);
    }
    *mask = (uint8_t)(bits & ~out);
    return keep & ~out;
}

/* Where a tile of an upright cover lies, whose s is the same in each row. Most lie
 * inside the curve, or outside a large one. `across` is set. */
static enum cover_tile_place place_upright(const struct line *across, const int32_t *t,
                                           const struct line *along)
{
    if (across->far <= 0)
        return COVER_TILE_INSIDE;
    /* The rows between the first and the last differ from a straight line by the
     * rounding of their steps. */
    int32_t step = (t[2] - t[0]) / TILE, step_below = step + (t[3] - t[1]);
    int32_t first = t[0] - along->middle, low = first + (TILE - 1) * t[1];
    int32_t far = 0, near = 0;
    find_ends(first, first + (TILE - 1) * step, low, low + (TILE - 1) * step_below,
              &near, &far);
    far += along->bias + TILE;
    near = near + along->bias > along->most ? along->most : near + along->bias;
    const struct pixel_size pixel = {size(across->step),
                                     larger(size(step), size(step_below)) + size(t[1])};
    if (far <= 0 || across->far <= whole_until(&form, &pixel, far))
        return COVER_TILE_INSIDE;
    return across->near >= outside_from(&form, &pixel, near - TILE) ? COVER_TILE_OUTSIDE
                                                                    : COVER_TILE_CUT;
}

/* Takes the pixels outside the curve out of the mask and lists the pixels on the
 * curve in `edge`. Both get their depth back, so that a cover further back, drawn
 * later, fills them. Pixels that are mostly inside keep the new depth. Returns 0 for
 * a tile outside the curve. */
static int cut(void *tile, const int32_t *s, const int32_t *t, int32_t t_end,
               uint8_t *mask)
{
    int tested = apple.all == GLTile_TestDepth;
    int upright = !(s[1] | s[3]); /* s is the same in each row */
    const struct steps down = {s[1] >> form.fine, t[1] >> form.fine};
    struct line across, along;
    set_start(&along, start_along(t[1], t_end), t_end);
    set_start(&across, start_across((s[2] - s[0]) / TILE), WHOLE);
    set_line(&across, s[0], s[2]);
    struct pixel_size pixel = {size(across.step) + size(s[1]), 0};
    if (upright) {
        enum cover_tile_place at = place_upright(&across, t, &along);
        if (at == COVER_TILE_INSIDE)
            return 1;
        if (at == COVER_TILE_OUTSIDE) {
            if (tested)
                copy_depth(RV_FIELD(tile, GLTile_depth, struct depths *), depth_before);
            return 0;
        }
    }

    uint16_t *pixels = RV_FIELD(tile, GLTile_color, uint16_t *);
    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    const uint16_t *before = (const uint16_t *)depth_before;
    for (int y = 0; y < TILE;
         y++, pixels += RV_FIELD(tile, GLTile_color_stride, int32_t)) {
        if (!mask[y])
            continue;
        if (!upright) {
            int32_t left = s[0] + y * s[1], right = s[2] + y * s[3];
            set_start(&across, start_across((right - left) / TILE), WHOLE);
            set_line(&across, left, right);
            pixel.s = size(across.step) + size(s[1]);
        }
        set_line(&along, t[0] + y * t[1], t[2] + y * t[3]);
        pixel.t = size(along.step) + size(t[1]);
        if (across.far <= 0 || along.far <= 0)
            continue;
        unsigned back = mask[y];
        int listed = edges;
        back &= ~cut_row(&across, &along, &down, &pixel, &mask[y], pixels);
        if (!tested)
            continue;
        for (; listed < edges; listed++) {
            int place = y * TILE + (int)(edge[listed].pixel - pixels);
            edge[listed].place = (uint8_t)place;
            edge[listed].depth = depth[place];
        }
        for (int i = y * TILE; back; back >>= 1, i++)
            if (back & 1)
                depth[i] = before[i];
    }
    return 1;
}

/* `t` in the steps of a cover: the picture of a reflection is its lower half. */
static const int32_t *t_of_cover(const int32_t *t, int32_t half[4])
{
    if (rounding != TOP_TWO)
        return t;
    for (int i = 0; i < 4; i++)
        half[i] = t[i] / 2;
    return half;
}

static int32_t t_end_of_cover(void)
{
    return rounding == TOP_TWO ? 0 : WHOLE;
}

/* The sides of a cover are upright, so that s is the same in each row. */
static int near_corner(const int32_t *s, const int32_t *t, int32_t t_end)
{
    return near_end(s[0], s[2], curve, WHOLE) &&
           (near_end(t[0], t[2], curve + t[1], t_end) ||
            near_end(t[0] + TILE * t[1], t[2] + TILE * t[3], curve + t[1], t_end));
}

/* part_inside for an eased curve and a quad whose s is the same in each row. */
static inline int part_of_pixel(int32_t left, int32_t x, int32_t y, int sign,
                                int32_t s_right, int32_t t_right, int32_t t_down)
{
    int32_t y2 = y * y * sign;
    int32_t right = size(x * x * s_right + y2 * t_right), down = size(y2 * t_down);
    int32_t slope = right > down ? right + down / 8 * 3 : down + right / 8 * 3;
    slope = slope / 128 + 1;
    left = left / 3 * 2;
    if (left >= slope * 127)
        return 255;
    if (left <= slope * -128)
        return 0;
    int32_t rest = size(left), part = 0;
    for (int bit = 6; bit >= 0; bit--) /* rest / slope */
        if (rest >= slope << bit) {
            rest -= slope << bit;
            part += 1 << bit;
        }
    return left < 0 ? 128 - part : 128 + part;
}

static int cut_waits; /* the pixels in `edge` wait until all covers are drawn */

#ifdef __arm__
__attribute__((optimize("O2")))
#endif
static enum cover_tile_place cut_tile(const int32_t s[4], const int32_t t[4],
                                      const uint16_t *color, uint8_t shown[TILE],
                                      uint8_t kept[TILE])
{
    int32_t half[4], t_end = t_end_of_cover();
    struct line across, along;
    t = t_of_cover(t, half);
    if (!near_corner(s, t, t_end))
        return COVER_TILE_INSIDE;
    set_start(&along, start_along(t[1], t_end), t_end);
    set_start(&across, start_across((s[2] - s[0]) / TILE), WHOLE);
    set_line(&across, s[0], s[2]);
    enum cover_tile_place at = place_upright(&across, t, &along);
    if (at != COVER_TILE_CUT)
        return at;

    const struct form of_quad = form;
    const struct steps down = {0, t[1] >> of_quad.fine};
    struct pixel_size pixel = {size(across.step), 0};
    int count = 0;
    cut_waits = collecting;
    /* s and what it takes of the curve are the same in each row. */
    int32_t past[TILE], rest[TILE], at_s = across.at;
    int first = 0, last = -1;
    for (int x = 0; x < TILE; x++, at_s += across.step) {
        past[x] = past_start(&across, at_s);
        if (past[x] <= 0)
            continue;
        int32_t of_fine = past[x] >> of_quad.fine;
        rest[x] = of_quad.cube - of_fine * of_fine * of_fine;
        first = last < 0 ? x : first;
        last = x;
    }
    /* The columns that the curve can reach. */
    const unsigned near_side = (2u << last) - (1u << first);
    for (int y = 0; y < TILE; y++, color += PICTURE_WIDTH) {
        unsigned bits = shown[y], keep = bits, out = 0;
        kept[y] = (uint8_t)bits;
        if (!bits)
            continue;
        set_line(&along, t[0] + y * t[1], t[2] + y * t[3]);
        pixel.t = size(along.step) + size(t[1]);
        if (along.far <= 0)
            continue;
        int32_t whole = larger(whole_until(&of_quad, &pixel, along.far), 0);
        if (across.far <= whole)
            continue;
        int32_t outside = outside_from(&of_quad, &pixel, along.near);
        if (across.near >= outside) {
            shown[y] = kept[y] = 0;
            continue;
        }
        const int32_t s_step = across.step >> of_quad.fine,
                      t_step = along.step >> of_quad.fine;
        int32_t clear = clear_of(&of_quad, across.step, along.step, &down);
        int32_t at_t = along.at + first * along.step;
        at_s = across.at + first * across.step;
        unsigned left_bits = (bits & near_side) >> first;
        for (int x = first; left_bits;
             x++, at_t += along.step, at_s += across.step, left_bits >>= 1) {
            if (!(left_bits & 1) || past[x] <= whole)
                continue;
            if (past[x] >= outside) {
                out |= 1u << x;
                continue;
            }
            int32_t past_t = past_start(&along, at_t);
            if (past_t <= 0)
                continue;
            int32_t of_s = past[x] >> of_quad.fine, of_t = past_t >> of_quad.fine;
            int32_t left = of_quad.circle ? to_curve(&of_quad, of_s, of_t)
                                          : rest[x] - of_t * of_t * of_t;
            if (left >= clear)
                continue;
            int part = 0, sign = (at_s ^ at_t) >= 0 ? 1 : -1;
            if (left > -clear)
                part = of_quad.circle ? part_inside(&of_quad, left, of_s, of_t, sign,
                                                    s_step, t_step, &down)
                                      : part_of_pixel(left, of_s, of_t, sign, s_step,
                                                      t_step, down.t);
            if (part == 255)
                continue;
            if (!part) {
                out |= 1u << x;
                continue;
            }
            edge[count].pixel = (uint16_t *)color + x;
            edge[count].before = color[x];
            edge[count].place = (uint8_t)(y * TILE + x);
            edge[count++].part = (uint8_t)part;
            if (cut_waits || part < MOSTLY)
                keep &= ~(1u << x);
        }
        shown[y] = (uint8_t)(bits & ~out);
        kept[y] = (uint8_t)(keep & ~out);
    }
    edges = count;
    if (cut_waits && late_count + count > LATE) { /* no room to wait */
        cut_waits = 0;
        while (count--)
            if (edge[count].part >= MOSTLY)
                kept[edge[count].place / TILE] |=
                    (uint8_t)(1u << edge[count].place % TILE);
    }
    return COVER_TILE_CUT;
}

static void cut_drawn(const void *tile, int x, int y, const uint16_t depth[TILE])
{
    late_surface = RV_FIELD(tile, GLTile_surface, const uint8_t *);
    for (int i = 0; i < edges; i++) {
        unsigned place = edge[i].place;
        uint16_t *pixel = edge[i].pixel;
        if (cut_waits) {
            late[late_count++] = (struct late){.x = (unsigned)x + place % TILE,
                                               .y = (unsigned)y + place / TILE,
                                               .part = edge[i].part,
                                               .color = *pixel,
                                               .depth = depth[place % TILE]};
            *pixel = edge[i].before;
        } else {
            *pixel = mix565(*pixel, edge[i].before, edge[i].part);
        }
    }
}

static void draw_tile(void *tile, int32_t *varyings, uint8_t *mask)
{
    const int32_t *s = &RV_FIELD(varyings, GLTileVaryings_s, int32_t);
    int32_t half[4], t_end = t_end_of_cover();
    const int32_t *t = t_of_cover(&RV_FIELD(varyings, GLTileVaryings_t, int32_t), half);
    edges = 0;
    if (near_corner(s, t, t_end) && !cut(tile, s, t, t_end, mask))
        return;
    apple.draw(tile, varyings, mask);
    if (keep_for_later(tile))
        return;
    while (edges--)
        *edge[edges].pixel =
            mix565(*edge[edges].pixel, edge[edges].before, edge[edges].part);
}

/* The firmware picks the tile functions at the start of a draw. */
static uint32_t begin_draw(void *tile, const void *next)
{
    uint32_t result = rv_hook_next(next, (uint32_t)tile, 0, 0, 0, 0, 0);
    if (rounding == NONE)
        return result;
    set_curve();
    find_bounds(&bounds[turned_over]);
    apple.tile = tile;
    apple.all = RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *);
    apple.spans = RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *);
    apple.draw = RV_FIELD(tile, GLTile_draw_function, draw_fn *);
    RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) = cover_all;
    RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) = cover_spans;
    RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_tile;
    int halves = rounding == TOP_TWO ? 2 : 1; /* the steps of t to one of the cover's */
    quad = (struct cover_quad){(void *)apple.draw,   curve,    curve * halves,
                               rounding == ALL_FOUR, cut_tile, cut_drawn};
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
    form.circle = cover_corners_round();
    turn = turn_of(renderer);
    turned_over = shows_back(renderer);
    if (turned_over) {
        curve = WHOLE / COVER_SIDE * page_reach() / 2;
        form.circle = 0;
    }
    find_drops(&drops[turned_over]);
    drops_last = drops[turned_over].rows;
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
    RV_HOOK_FILTER(RV_SITE_CoverFlowView_DrawList_call, draw_list),
};
static int corners_hooked;

void cover_corners_set(int choice)
{
    corners_choice = choice;
}

const struct cover_quad *cover_corners_quad(void)
{
    return apple.tile ? &quad : NULL;
}

const uint16_t *cover_corners_drops(void)
{
    return corners_hooked ? drops_last : NULL;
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
    if (corners_hooked && !late)
        late = rv_alloc(self, LATE * sizeof *late);
    if (!corners_hooked && late) {
        rv_free(self, late);
        late = NULL;
    }
}
