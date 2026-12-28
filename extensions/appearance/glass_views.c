/* SPDX-License-Identifier: GPL-3.0-only */

/* The covers of Cover Flow and Now Playing are drawn into an RGB565 picture on a
 * layer of its own, and Apple's text and controls lie on the layer above. The glass is
 * painted into that picture after the covers, so what is on it stays sharp.
 *
 * Now Playing has a template of views for each thing its lowest rows show: playback,
 * scrubbing, volume, rating, shuffle, Genius. The visible one decides which pane is
 * drawn. When one replaces another, both slide, and the firmware draws the covers'
 * picture for each step. Each pane is drawn where its controls are at that step.
 * Without a slide the picture is only drawn again when something asks for it, so a
 * template that is shown with another width of pane does. */

#include "glass_views.h"
#include "corner.h"
#include "ext.h"
#include "flat_cover.h"
#include "glass.h"
#include "glass_lists.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"
#include "style.h"
#include "glass_defaults.inc" /* needs the sizes of rvt.h */
#include <stddef.h>

enum {
    WIDTH = 320,
    HEIGHT = 240,
    BUBBLE_TOP = 185,
    BUBBLE_HEIGHT = 45, /* the same space above and below Apple's two lines */
    BESIDE = 22,        /* on each side of the longer line */
    TEXT_TOP = 7,       /* of the letters in it, and as much below them */
    TEXT_ROOM = 8,      /* between the ends of a scrolling line and the pane's edge */
    TITLE_LEFT = 10,    /* of both lines, where Apple has them. The same on the right */
    PILL_LEFT = 10,
    PILL_TOP = 196,
    PILL_HEIGHT = 31,
    UP = 4,         /* how far all that lies on it moves up */
    INSET = 12,     /* how far the times move in from the edge */
    BAR_MIDDLE = 8, /* of Apple's bar without its reflection, below the view's top */
    BAR_INSET = 2,  /* the slim bar in the view of Apple's */
    VOLUME_INSET = 4,
    GAP = 2,        /* at a chapter */
    KNOB_ROOM = 9,  /* from the middle of the knob to the end of the view */
    DIAMOND_UP = 7, /* its middle in the picture, which has its reflection below */
    CHOICE_TOP = 3, /* of the chosen shuffle mode, in its view */
    CHOICE_HEIGHT = 21,
    CHOICE_ALPHA = 235,
    SLIDER_TOP =
        3, /* of the groove of Genius in its view, in the middle like the text */
    SLIDER_HEIGHT = 23,
    THUMB_INSET = 2, /* the knob in it */
    THUMB_HEIGHT = SLIDER_HEIGHT - 2 * THUMB_INSET,
    THUMB_ROW = 6,    /* the first row of Apple's knob that shows */
    THUMB_MARGIN = 4, /* the shadow at its sides */
    THUMB_ROUND = (THUMB_HEIGHT + 1) / 2,
    SYMBOL_FREE = 8, /* how far the knob has moved when the symbol may show */
};

/* The look is the first bytes of a pane. */
_Static_assert(offsetof(struct glass_look, tint_top) == RVT_GLASS_TINT_TOP &&
                   offsetof(struct glass_look, light_top) == RVT_GLASS_LIGHT_TOP &&
                   offsetof(struct glass_look, shade) == RVT_GLASS_EDGE_SHADE &&
                   offsetof(struct glass_look, bend) == RVT_GLASS_BEND &&
                   offsetof(struct glass_look, vivid) == RVT_GLASS_SATURATION &&
                   offsetof(struct glass_look, clear) == RVT_GLASS_CLEARNESS &&
                   offsetof(struct glass_look, cast) == RVT_GLASS_EDGE_REFLECTION &&
                   offsetof(struct glass_look, floor) ==
                       RVT_GLASS_EDGE_MIN_BRIGHTNESS &&
                   sizeof(struct glass_look) == RVT_GLASS_RADIUS,
               "a pane begins with its look");

static int flow_bound, playing_bound;  /* the hooks of a screen */
static uint8_t theme[RVT_GLASS_BYTES]; /* the look's, all zero without glass */
static uint8_t used[RVT_GLASS_BYTES];  /* what the setting makes of it */
static int choice;                     /* the setting */

const rv_text_id glass_labels[GLASS_CHOICES] = {RV_TEXT(theme), RV_TEXT_STOCK(on),
                                                RV_TEXT_STOCK(off)};
const rv_text_id glass_captions[GLASS_CHOICES] = {RV_TEXT(covers, use_theme_default),
                                                  RV_TEXT(glass, every_theme),
                                                  RV_TEXT(glass, no_panes)};

/* What the panes are drawn with, there while one of them is glass. */
static struct {
    struct glass_work work;
    struct glass_shape shape;
    const uint8_t *shape_of; /* the pane it was made for */
    struct glass_look look;
} *glass;

const uint8_t *glass_pane(unsigned element)
{
    /* A switch asks for the bar before the panes follow it. */
    const uint8_t *from = element == RVT_GLASS_SELECTION_BAR ? theme : used;
    return from[0] & 1u << element
               ? from + RVT_GLASS_PANES + element * RVT_GLASS_PANE_BYTES
               : NULL;
}

void glass_set(const uint8_t *section)
{
    if (section)
        memcpy(theme, section, sizeof theme);
    else
        memset(theme, 0, sizeof theme);
}

void glass_choose(int value)
{
    choice = value;
}

static int light(const uint8_t *color)
{
    return color[0] + 2 * color[1] + color[2] > 4 * 127;
}

struct glass_rect glass_paint(uint16_t *picture, int width, int height, int across,
                              const struct glass_rect *at, const uint8_t *pane)
{
    if (glass->shape_of != pane) {
        memcpy(&glass->look, pane, sizeof glass->look);
        if (pane[RVT_GLASS_FLAGS] & RVT_GLASS_FLAG_ACCENT)
            memcpy(glass->look.tint, style_color(RVT_ROLE_ACCENT_FILL), 3);
        glass_make_shape(&glass->shape, pane[RVT_GLASS_RADIUS], &glass->look,
                         light(style_color(RVT_ROLE_TEXT)),
                         pane[RVT_GLASS_FLAGS] >> RVT_GLASS_SOFTNESS_SHIFT & 3);
        glass->shape_of = pane;
    }
    glass_draw(picture, width, height, across, at, &glass->shape, &glass->look,
               &glass->work);
    return glass_changes(at, &glass->look, width, height);
}

static void draw_pane(const uint8_t *pane, const struct glass_rect *at)
{
    void *picture = NULL;
    GameGraphics_GetCurrentPixelBuffer(&picture);
    if (picture)
        glass_paint(picture, WIDTH, HEIGHT, WIDTH, at, pane);
}

static void *top_view(void *view)
{
    void *parent;
    while ((parent = RV_FIELD(view, View_parent, void *)) != NULL)
        view = parent;
    return view;
}

/* What finds the firmware's templates, NULL before its screens are there. */
static void *template_owner(void)
{
    uint8_t *manager = UI_GetLayoutManager();
    return manager ? RV_FIELD(manager, LayoutManager_template_owner, void *) : NULL;
}

/* Cover Flow */

/* A line of the title, and what its width was measured from. */
struct line {
    uint32_t id;
    const void *covers; /* the view of the covers it was found for */
    uint8_t *view;
    uint32_t sum;
    int width;
};

static struct line lines[2] = {{.id = RES_CoverFlow_AlbumTitle_Text},
                               {.id = RES_CoverFlow_AlbumArtist_Text}};

/* The width of a line, 0 for one that does not show. The search and the measuring take
 * long, so both only happen for another screen or text. */
static int line_width(struct line *line, void *covers)
{
    uint8_t *view = line->view;
    if (line->covers != covers || !view ||
        RV_FIELD(view, View_id, uint32_t) != line->id) {
        view = View_FindViewById(top_view(covers), line->id);
        line->covers = covers;
        line->view = view;
        line->sum = 0;
    }
    const char *text = view ? RV_FIELD(view, TextView_text, const char *) : NULL;
    if (!text || !*text || !View_IsVisible(view))
        return 0;
    uint32_t sum = 1;
    for (const char *c = text; *c; c++)
        sum = sum * 31 + (uint8_t)*c;
    if (sum != line->sum) {
        line->sum = sum;
        line->width = GraphicsContext_MeasureUtf8(view + TextView_context, text);
    }
    return line->width;
}

static int title_left = TITLE_LEFT; /* where both lines begin now */

/* The firmware scrolls a line that is wider than its view. The template has each view
 * twice, the second for what slides out. */
static void place_title(int left)
{
    if (title_left == left)
        return;
    void *owner = template_owner();
    void *template = owner ? UI_FindTemplateView(owner, RES_CoverFlow_Template) : NULL;
    if (!template)
        return;
    unsigned count = RV_FIELD(template, View_child_count, uint32_t);
    void **views = RV_FIELD(template, View_child_items, void **);
    for (unsigned i = 0; i < count; i++) {
        uint32_t id = RV_FIELD(views[i], View_id, uint32_t);
        int32_t *from = &RV_FIELD(
            views[i], View_constraints + ViewConstraints_left_offset, int32_t);
        int32_t *to = &RV_FIELD(
            views[i], View_constraints + ViewConstraints_right_offset, int32_t);
        if ((id != lines[0].id && id != lines[1].id) || *from != title_left ||
            *to != -title_left)
            continue;
        *from = left;
        *to = -left;
        View_RequestLayout(views[i]);
    }
    title_left = left;
}

/* Where the lines begin on the widest pane: past what its corner takes from the first
 * row of the letters. */
static int title_start(const uint8_t *pane)
{
    int cut = 0;
    while (corner_coverage(cut, TEXT_TOP, pane[RVT_GLASS_RADIUS]) < 255)
        cut++;
    return WIDTH / 2 - pane[RVT_GLASS_EXTRA + 1] + cut + TEXT_ROOM;
}

/* Before the first picture, so that no line shows at Apple's width. */
static uint32_t show_covers(void *view, uint32_t shown, const void *next)
{
    const uint8_t *pane = glass_pane(RVT_GLASS_COVER_FLOW);
    if (pane && RV_FIELD(view, View_id, uint32_t) == RES_CoverFlow_Template)
        place_title(title_start(pane));
    return rv_hook_next(next, (uint32_t)view, shown, 0, 0, 0, 0);
}

static uint32_t draw_covers(uint32_t list, const void *next)
{
    uint32_t result = rv_hook_next(next, list, 0, 0, 0, 0, 0);
    const uint8_t *pane = glass_pane(RVT_GLASS_COVER_FLOW);
    if (pane)
        place_title(title_start(pane)); /* another theme's pane has other sizes */
    uint8_t *covers = (uint8_t *)list - CoverFlowView_list;
    int title = line_width(&lines[0], covers), artist = line_width(&lines[1], covers);
    if (!pane || (!title && !artist))
        return result;
    int width = (title > artist ? title : artist) + 2 * BESIDE;
    int least = 2 * pane[RVT_GLASS_EXTRA], most = 2 * pane[RVT_GLASS_EXTRA + 1];
    width = (width < least ? least : width > most ? most : width) & ~1;
    struct glass_rect at = {(int16_t)((WIDTH - width) / 2), BUBBLE_TOP, (int16_t)width,
                            BUBBLE_HEIGHT};
    draw_pane(pane, &at);
    return result;
}

/* Now Playing */

/* The templates of its lowest rows. The firmware makes them once, when it starts, and
 * keeps them. A pane fits around `from` to `to`. */
static struct mode {
    uint32_t template, bar;
    int16_t from, to;
    void *view;
} modes[] = {
    {RES_NowPlaying_White_Progress_Template, RES_NowPlaying_White_Progress_View, 0, 0,
     0},
    {RES_NowPlaying_White_Scrub_Template, RES_NowPlaying_White_Scrub_View, 0, 0, 0},
    {RES_NowPlaying_White_Volume_Template, RES_NowPlaying_White_Volume_ProgressView, 0,
     0, 0},
    {RES_NowPlaying_Rating_Template, 0, 82, 238, 0},
    {RES_NowPlaying_ShuffleSelector_Template, 0, 24, 296, 0},
    {RES_NowPlaying_Genius_Template, 0, 44, 276, 0},
};

/* Where Apple places what lies on the pane, and where it is on glass. The bar lies
 * between the placeholders and the times beside the bar, so they follow. */
static const struct place {
    uint32_t id;
    uint8_t constraint;
    int16_t apple, glass;
} places[] = {
    {RES_NowPlaying_White_Progress_LeftPlaceholder_View, ViewConstraints_left_offset,
     10, 10 + INSET},
    {RES_NowPlaying_White_Progress_RightPlaceholder_View, ViewConstraints_right_offset,
     -10, -10 - INSET},
    {RES_NowPlaying_White_Progress_TimeElapsed_View, ViewConstraints_top_offset, 209,
     209 - UP},
    {RES_NowPlaying_White_Progress_TimeRemaining_View, ViewConstraints_top_offset, 209,
     209 - UP},
    {RES_NowPlaying_White_Progress_View, ViewConstraints_top_offset, 207, 207 - UP},
    {RES_NowPlaying_White_Scrub_LeftPlaceholder_View, ViewConstraints_left_offset, 10,
     10 + INSET},
    {RES_NowPlaying_White_Scrub_RightPlaceholder_View, ViewConstraints_right_offset,
     -10, -10 - INSET},
    {RES_NowPlaying_White_Scrub_TimeElapsed_View, ViewConstraints_top_offset, 209,
     209 - UP},
    {RES_NowPlaying_White_Scrub_TimeRemaining_View, ViewConstraints_top_offset, 209,
     209 - UP},
    {RES_NowPlaying_White_Scrub_View, ViewConstraints_top_offset, 207, 207 - UP},
    {RES_NowPlaying_White_Volume_ProgressView, ViewConstraints_top_offset, 207,
     207 - UP},
    {RES_NowPlaying_White_VolumeLeft_ImageView, ViewConstraints_top_offset, 207,
     207 - UP},
    {RES_NowPlaying_White_VolumeRight_ImageView, ViewConstraints_top_offset, 207,
     207 - UP},
    /* The stars have a reflection below them, so their middle is higher. */
    {RES_NowPlaying_Rating_Star_View, ViewConstraints_top_offset, 200, 201},
    /* The icon follows the modes. What shows of both is in the middle. */
    {RES_ShuffleSlider_Option_View, ViewConstraints_top_offset, 203, 202 - UP},
    {RES_ShuffleSlider_Option_View, ViewConstraints_left_offset, 65, 78},
    {RES_GeniusSlider_Text, ViewConstraints_top_offset, 212, 209 - UP},
    {RES_GeniusSlider_Text, ViewConstraints_left_offset, 40, 60},
    {RES_GeniusSlider_Text, ViewConstraints_right_offset, -140, -120},
    {RES_GeniusSlider_Slider_View, ViewConstraints_top_offset, 204, 201 - UP},
    {RES_GeniusSlider_Slider_View, ViewConstraints_right_offset, -80, -60},
};

static int placed;      /* the controls are where the glass has them */
static int drawn_width; /* of the last pane */

/* A template has each view twice, the second for what slides out. */
static void place_views(void *template, int on)
{
    unsigned count = RV_FIELD(template, View_child_count, uint32_t);
    void **views = RV_FIELD(template, View_child_items, void **);
    for (unsigned i = 0; i < count; i++)
        for (const struct place *p = places; p < places + RV_COUNT(places); p++) {
            int32_t *offset =
                &RV_FIELD(views[i], View_constraints + p->constraint, int32_t);
            if (RV_FIELD(views[i], View_id, uint32_t) != p->id ||
                *offset != (on ? p->apple : p->glass))
                continue;
            *offset = on ? p->glass : p->apple;
            View_RequestLayout(views[i]);
        }
}

/* Not before the firmware's screens are there: its layout manager needs them. A
 * template that is shown tells that they are. */
static void place_controls(int on)
{
    if (placed == on)
        return;
    void *owner = template_owner();
    if (!owner)
        return;
    for (struct mode *mode = modes; mode < modes + RV_COUNT(modes); mode++) {
        mode->view = UI_FindTemplateView(owner, mode->template);
        if (!mode->view)
            return; /* the next draw tries again */
    }
    for (unsigned i = 0; i < RV_COUNT(modes); i++)
        place_views(modes[i].view, on);
    placed = on;
}

/* How far the controls of a template have slid from their place. While they slide, each
 * is in a window of its own. */
static int slid(const void *template)
{
    unsigned count = RV_FIELD(template, View_child_count, uint32_t);
    void **views = RV_FIELD(template, View_child_items, void **);
    for (unsigned i = 0; i < count; i++) {
        const void *window = RV_FIELD(views[i], View_window, const void *);
        if (window && View_IsVisible(views[i]))
            return RV_FIELD(window, Window_origin_x, int32_t) -
                   RV_FIELD(views[i], View_bounds + 4, int32_t);
    }
    return 0;
}

/* The pane under the controls of a template, 0 when they do not show. */
static int find_pane(const struct mode *mode, const uint8_t *pane,
                     struct glass_rect *at)
{
    if (!mode->view || !View_IsVisible(mode->view))
        return 0;
    *at = (struct glass_rect){PILL_LEFT, PILL_TOP, WIDTH - 2 * PILL_LEFT, PILL_HEIGHT};
    if (mode->to && !(pane[RVT_GLASS_FLAGS] & RVT_GLASS_FLAG_FULL)) {
        at->left = mode->from;
        at->width = mode->to - mode->from;
    }
    at->left = (int16_t)(at->left + slid(mode->view));
    return 1;
}

/* The last step of a cover's draw: its smoothed edges. */
static uint32_t draw_playing(uint32_t target, const void *next)
{
    uint32_t result = rv_hook_next(next, target, 0, 0, 0, 0, 0);
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    struct glass_rect at;
    if (!pane || !flat_cover_view())
        return result;
    place_controls(1);
    drawn_width = 0;
    for (unsigned i = 0; i < RV_COUNT(modes); i++)
        if (find_pane(&modes[i], pane, &at)) {
            draw_pane(pane, &at);
            drawn_width = at.width;
        }
    return result;
}

/* `value` between the least and the greatest one as a part of `length`. */
static int part_of(int value, int least, int greatest, int length)
{
    uint32_t range = greatest > least ? (uint32_t)(greatest - least) : 0;
    uint32_t done = value > least ? (uint32_t)(value - least) : 0;
    while (range >> 20) {
        range >>= 1;
        done >>= 1;
    }
    done = done < range ? done : range;
    return range ? (int)(done * (uint32_t)length / range) : 0;
}

int glass_surface(const void *view, const void *context, struct surface *s)
{
    int32_t local[4];
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    if (!bitmap || RV_FIELD(bitmap, Bitmap_format, uint16_t) != BMapFormat_BGRA8888 ||
        !RV_FIELD(bitmap, Bitmap_pixels, void *))
        return 0;
    const int32_t *size = &RV_FIELD(bitmap, Bitmap_bounds, int32_t);
    const int32_t *clip = &RV_FIELD(context, GraphicsContext_clip_top, int32_t);
    View_GetLocalBounds((void *)view, local);
    int y = local[0] + RV_FIELD(context, GraphicsContext_origin_y, int32_t);
    int x = local[1] + RV_FIELD(context, GraphicsContext_origin_x, int32_t);
    int top = clip[0] > size[0] ? clip[0] : size[0];
    int left = clip[1] > size[1] ? clip[1] : size[1];
    int bottom = clip[2] < size[2] ? clip[2] : size[2];
    int right = clip[3] < size[3] ? clip[3] : size[3];
    s->stride = (int)RV_FIELD(bitmap, Bitmap_stride, uint32_t);
    s->pixels = RV_FIELD(bitmap, Bitmap_pixels, uint8_t *) + (y - size[0]) * s->stride +
                (x - size[1]) * 4;
    s->clip = (struct glass_rect){(int16_t)(left - x), (int16_t)(top - y),
                                  (int16_t)(right - left), (int16_t)(bottom - top)};
    s->all =
        (struct glass_rect){(int16_t)(size[1] - x), (int16_t)(size[0] - y),
                            (int16_t)(size[3] - size[1]), (int16_t)(size[2] - size[0])};
    return bottom > top && right > left;
}

/* The radius of the shuffle choice and the slider of Genius. */
static int control_radius(const uint8_t *pane)
{
    return pane[RVT_GLASS_EXTRA + 5] >> RVT_GLASS_CONTROL_RADIUS_SHIFT;
}

static void set_color(uint8_t out[4], const uint8_t *color, unsigned alpha)
{
    memcpy(out, color, 3);
    out[3] = (uint8_t)alpha;
}

/* Apple's diamond, or a round knob, on the end of the filled part. */
static void draw_knob(void *view, void *context, const struct surface *s, int x, int y,
                      int round)
{
    if (round) {
        static const uint8_t white[3] = {255, 255, 255};

        enum { KNOB = 13 };
        struct glass_bar knob = {.radius = GLASS_ROUND};
        struct glass_rect at = {(int16_t)(x - KNOB / 2 - 1), (int16_t)(y - KNOB / 2),
                                KNOB + 2, KNOB + 1};
        knob.groove[3] = 50;
        glass_draw_bar(s->pixels, s->stride, &at, 0, &knob, &s->clip);
        at = (struct glass_rect){(int16_t)(x - KNOB / 2), (int16_t)(y - KNOB / 2), KNOB,
                                 KNOB};
        set_color(knob.groove, white, 255);
        glass_draw_bar(s->pixels, s->stride, &at, 0, &knob, &s->clip);
        return;
    }
    uint8_t *cache = RV_FIELD(view, ProgressBar_thumb_cache, uint8_t *);
    int32_t size[4];
    if (!cache)
        return;
    BitmapCache_GetRect(size, cache); /* loads it */
    if (!cache[BitmapCache_loaded])
        return;
    int32_t local[4];
    View_GetLocalBounds(view, local);
    int height = size[2] - size[0], width = size[3] - size[1];
    int32_t to[4] = {local[0] + y - DIAMOND_UP, local[1] + x - width / 2, 0, 0};
    to[2] = to[0] + height;
    to[3] = to[1] + width;
    BitmapCache_Draw(cache, context, size, to, 255);
}

static int bar_mode(uint32_t id)
{
    for (unsigned i = 0; i < RV_COUNT(modes); i++)
        if (modes[i].bar && modes[i].bar == id)
            return 1;
    return 0;
}

/* Where a chapter begins the slim bar has a gap. `on` is there while its marks are
 * drawn. */
static struct gaps {
    const struct surface *on;
    int top, height;
    int32_t left; /* of the view */
} gaps;

static uint32_t draw_mark(uint32_t cache, uint32_t context, uint32_t source,
                          const int32_t *rect, const void *next, uint32_t alpha)
{
    const struct surface *s = gaps.on;
    if (!s)
        return rv_hook_next(next, cache, context, source, (uint32_t)rect, alpha, 0);
    const struct glass_rect *clip = &s->clip;
    int x = rect[1] - gaps.left;
    for (int py = gaps.top; py < gaps.top + gaps.height; py++)
        for (int px = x; px < x + GAP; px++)
            if (py >= clip->top && py < clip->top + clip->height && px >= clip->left &&
                px < clip->left + clip->width)
                ((uint32_t *)(s->pixels + py * s->stride))[px] = 0;
    return 0;
}

/* The slim bar in place of Apple's. Its bitmaps load as in Apple's draw. */
static uint32_t draw_bar(void *view, uint32_t argument, uint32_t clip, const void *next)
{
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    if (!pane || !bar_mode(id))
        return rv_hook_next(next, (uint32_t)view, argument, clip, 0, 0, 0);
    uint32_t context[GraphicsContext_bytes / 4];
    struct surface s;
    int32_t local[4];
    RV_METHOD(view, ProgressBar_load_bitmap_caches_method, void (*)(void *))(view);
    GraphicsContext_ConstructDefault(context);
    View_BindGraphicsContextToBounds(view, context);
    if (!glass_surface(view, context, &s))
        return 0;
    View_GetLocalBounds(view, local);
    int inset =
        id == RES_NowPlaying_White_Volume_ProgressView ? VOLUME_INSET : BAR_INSET;
    int height = pane[RVT_GLASS_EXTRA], width = local[3] - local[1] - 2 * inset;
    if (width < 4 * RVT_GLASS_BAR_MAX)
        return 0;
    static const uint8_t white[4] = {255, 255, 255, 255};
    uint8_t top[4];
    const uint8_t *fill = style_color(RVT_ROLE_ACCENT_FILL);
    color_mix(top, fill, white, 56);
    struct glass_bar colors;
    memcpy(colors.groove, pane + RVT_GLASS_EXTRA + 1, 4);
    colors.radius =
        pane[RVT_GLASS_EXTRA + 5] & ((1 << RVT_GLASS_CONTROL_RADIUS_SHIFT) - 1);
    set_color(colors.fill_top, top, 255);
    set_color(colors.fill_bottom, fill, 255);
    struct glass_rect at = {(int16_t)inset, (int16_t)(BAR_MIDDLE - height / 2),
                            (int16_t)width, (int16_t)height};
    int value = RV_METHOD(view, ProgressBar_value_method, int (*)(void *))(view);
    int filled = part_of(value, RV_FIELD(view, ProgressBar_minimum, int32_t),
                         RV_FIELD(view, ProgressBar_maximum, int32_t), 4 * width);
    int knob = RV_FIELD(view, ProgressBar_thumb_resource, uint32_t) != 0;
    if (knob) { /* stays whole at both ends */
        int least = 4 * (KNOB_ROOM - inset);
        filled = filled < least               ? least
                 : filled > 4 * width - least ? 4 * width - least
                                              : filled;
    }
    glass_draw_bar(s.pixels, s.stride, &at, filled, &colors, &s.clip);
    if (RV_FIELD(view, ProgressBar_marker_count, uint32_t)) {
        int32_t bar[4] = {local[0] + at.top, local[1] + at.left,
                          local[0] + at.top + at.height, local[1] + at.left + at.width};
        gaps = (struct gaps){&s, at.top, at.height, local[1]};
        /* Through the table: another extension may choose the marks. */
        RV_METHOD(view, ProgressBar_draw_markers_method,
                  void (*)(void *, void *, const int32_t *))(view, context, bar);
        gaps.on = NULL;
    }
    if (knob)
        draw_knob(view, context, &s, at.left + filled / 4, BAR_MIDDLE,
                  pane[RVT_GLASS_FLAGS] & RVT_GLASS_FLAG_SCRUBBER);
    return 0;
}

/* A template of Now Playing is shown or hidden. The covers' picture is drawn again when
 * the shown one takes another pane, which most of them do not. */
static uint32_t show_template(void *view, uint32_t shown, const void *next)
{
    uint32_t result = rv_hook_next(next, (uint32_t)view, shown, 0, 0, 0, 0);
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    struct glass_rect at;
    if (pane)
        place_controls(1);
    for (unsigned i = 0; pane && i < RV_COUNT(modes); i++) {
        if (modes[i].view != view || !find_pane(&modes[i], pane, &at) ||
            at.width == drawn_width)
            continue;
        void *cover = View_FindViewById(top_view(view), RES_NowPlaying_Animated_Image);
        if (cover)
            View_InvalidateBounds(cover);
    }
    return result;
}

int glass_holds(const void *view)
{
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    return (playing_bound && (id == RES_ShuffleSlider_Option_View ||
                              id == RES_GeniusSlider_Slider_View)) ||
           glass_lists_hold(view);
}

/* (context, rgba, view): a label of the shuffle selector. The view has the two colours,
 * so their place tells the chosen one. */
static uint32_t choice_color(uint32_t context, uint32_t rgba, uint32_t view,
                             const void *next)
{
    if (glass_holds((const void *)view)) {
        if (rgba == view + OptionBarView_selected_label_color)
            rgba = (uint32_t)style_color(RVT_ROLE_ON_ACCENT);
        else if (rgba == view + OptionBarView_label_color)
            rgba = (uint32_t)style_color(RVT_ROLE_TEXT);
    }
    return rv_hook_next(next, context, rgba, view, 0, 0, 0);
}

/* The same for the label of Genius. */
static uint32_t slider_color(uint32_t context, uint32_t rgba, uint32_t view,
                             const void *next)
{
    if (glass_holds((const void *)view))
        rgba = (uint32_t)style_color(RVT_ROLE_TEXT);
    return rv_hook_next(next, context, rgba, view, 0, 0, 0);
}

/* The shuffle selector without Apple's well. */
static uint32_t draw_well(void *view, uint32_t context, uint32_t rect, const void *next)
{
    if (RV_FIELD(view, View_id, uint32_t) == RES_ShuffleSlider_Option_View)
        return 0;
    return rv_hook_next(next, (uint32_t)view, context, rect, 0, 0, 0);
}

/* Like Apple's, it is drawn on the view's own context. */
static uint32_t draw_choice(void *view, uint32_t argument, const int32_t *rect,
                            const void *next)
{
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    struct surface s;
    int32_t local[4];
    if (!pane || RV_FIELD(view, View_id, uint32_t) != RES_ShuffleSlider_Option_View)
        return rv_hook_next(next, (uint32_t)view, argument, (uint32_t)rect, 0, 0, 0);
    if (!glass_surface(view, (uint8_t *)view + OptionBarView_context, &s))
        return 0;
    View_GetLocalBounds(view, local);
    struct glass_bar color = {.radius = (uint8_t)control_radius(pane)};
    set_color(color.groove, style_color(RVT_ROLE_ACCENT_FILL), CHOICE_ALPHA);
    struct glass_rect at = {(int16_t)(rect[1] - local[1]), CHOICE_TOP,
                            (int16_t)(rect[3] - rect[1]), CHOICE_HEIGHT};
    glass_draw_bar(s.pixels, s.stride, &at, 0, &color, &s.clip);
    return 0;
}

/* The slider of Genius: a groove, filled up to the knob. Apple's draw has the view, its
 * context and the place of the slider for each part. */
static uint32_t draw_groove(void *view, void *context, const int32_t *rect,
                            const void *next)
{
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    struct surface s;
    int32_t local[4];
    if (!pane)
        return rv_hook_next(next, (uint32_t)view, (uint32_t)context, (uint32_t)rect, 0,
                            0, 0);
    if (!glass_surface(view, context, &s))
        return 0;
    View_GetLocalBounds(view, local);
    struct glass_bar colors;
    memcpy(colors.groove, pane + RVT_GLASS_EXTRA + 1, 4);
    colors.radius = (uint8_t)control_radius(pane);
    set_color(colors.fill_top, style_color(RVT_ROLE_ACCENT_FILL), 255);
    memcpy(colors.fill_bottom, colors.fill_top, 4);
    struct glass_rect at = {(int16_t)(rect[1] - local[1]),
                            (int16_t)(rect[0] - local[0] + SLIDER_TOP),
                            (int16_t)(rect[3] - rect[1]), SLIDER_HEIGHT};
    int moved = RV_FIELD(view, GeniusSliderView_knob_offset, int32_t) + THUMB_MARGIN;
    glass_draw_bar(s.pixels, s.stride, &at, moved > 0 ? 4 * (moved + SLIDER_HEIGHT) : 0,
                   &colors, &s.clip);
    return 0;
}

static uint32_t draw_no_fill(void *view, uint32_t context, uint32_t rect,
                             const void *next)
{
    if (glass_pane(RVT_GLASS_NOW_PLAYING))
        return 0;
    return rv_hook_next(next, (uint32_t)view, context, rect, 0, 0, 0);
}

/* The symbol in the filled part. It lies still, so it stays hidden until the knob has
 * left it. */
static uint32_t draw_symbol(void *view, uint32_t context, uint32_t rect,
                            const void *next)
{
    if (glass_pane(RVT_GLASS_NOW_PLAYING) &&
        RV_FIELD(view, GeniusSliderView_knob_offset, int32_t) < SYMBOL_FREE)
        return 0;
    return rv_hook_next(next, (uint32_t)view, context, rect, 0, 0, 0);
}

/* The middle of Apple's knob, with corners that follow those of the groove. */
static uint32_t draw_thumb(void *view, void *context, const int32_t *rect,
                           const void *next)
{
    uint8_t *cache = RV_FIELD(view, GeniusSliderView_knob_cache, uint8_t *);
    uint32_t under[2][THUMB_HEIGHT][THUMB_ROUND];
    struct surface s;
    int32_t local[4], size[4];
    const uint8_t *pane = glass_pane(RVT_GLASS_NOW_PLAYING);
    if (!pane || !cache)
        return rv_hook_next(next, (uint32_t)view, (uint32_t)context, (uint32_t)rect, 0,
                            0, 0);
    BitmapCache_GetRect(size, cache); /* loads it */
    int width = size[3] - size[1] - 2 * (THUMB_MARGIN + THUMB_INSET);
    if (!cache[BitmapCache_loaded] || width < 2 * THUMB_ROUND ||
        size[2] - size[0] < THUMB_ROW + THUMB_HEIGHT ||
        !glass_surface(view, context, &s))
        return 0;
    View_GetLocalBounds(view, local);
    int x = rect[1] - local[1] + THUMB_INSET + THUMB_MARGIN +
            RV_FIELD(view, GeniusSliderView_knob_offset, int32_t);
    int y = rect[0] - local[0] + SLIDER_TOP + THUMB_INSET;
    int32_t from[4] = {size[0] + THUMB_ROW, size[1] + THUMB_MARGIN + THUMB_INSET, 0, 0};
    from[2] = from[0] + THUMB_HEIGHT;
    from[3] = from[1] + width;
    int32_t to[4] = {local[0] + y, local[1] + x, local[0] + y + THUMB_HEIGHT,
                     local[1] + x + width};
    int radius = control_radius(pane) - THUMB_INSET;
    radius = radius < 0 ? 0 : radius > THUMB_ROUND ? THUMB_ROUND : radius;
    for (int copy = 0; copy < 2; copy++) {
        for (int row = 0; row < THUMB_HEIGHT; row++)
            for (int i = 0; i < 2 * THUMB_ROUND; i++) {
                int right = i >= THUMB_ROUND, in = i - right * THUMB_ROUND;
                int px = right ? x + width - 1 - in : x + in, py = y + row;
                if (py < s.clip.top || py >= s.clip.top + s.clip.height ||
                    px < s.clip.left || px >= s.clip.left + s.clip.width)
                    continue;
                uint32_t *pixel = (uint32_t *)(s.pixels + py * s.stride) + px;
                uint32_t *was = &under[right][row][in];
                if (!copy)
                    *was = *pixel;
                else
                    *pixel = glass_mix_layers(
                        *was, *pixel,
                        corners_coverage(in, row, width, THUMB_HEIGHT, radius));
            }
        if (!copy)
            BitmapCache_Draw(cache, context, from, to, 255);
    }
    return 0;
}

/* After every other filter, Album Glow's among them: what they draw is behind. */
static const struct rv_hook flow_hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_DrawList_call, draw_covers, -20),
    RV_HOOK_FILTER(RV_SITE_TemplateView_SetShown_slot, show_covers),
};
static const struct rv_hook playing_hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_AlbumArt_EdgeLines_call, draw_playing, -20),
    RV_HOOK_FILTER_AT(RV_SITE_ProgressBar_Draw_slot, draw_bar, -20),
    /* After the filter of Chapter Marks, which leaves crowded ones out. */
    RV_HOOK_FILTER_AT(RV_SITE_ProgressBar_MarkerBlit_call, draw_mark, 10),
    RV_HOOK_FILTER(RV_SITE_TemplateView_SetShown_slot, show_template),
    RV_HOOK_FILTER(RV_SITE_OptionBarView_Draw_Well_call, draw_well),
    /* Before the colours of render.c. */
    RV_HOOK_FILTER_AT(RV_SITE_OptionBarView_DrawColor_call, choice_color, -20),
    RV_HOOK_FILTER_AT(RV_SITE_GeniusSliderView_DrawColor_call, slider_color, -20),
    RV_HOOK_FILTER(RV_SITE_OptionBarView_Draw_Thumb_call, draw_choice),
    RV_HOOK_FILTER(RV_SITE_GeniusSliderView_Draw_Well_call, draw_groove),
    RV_HOOK_FILTER(RV_SITE_GeniusSliderView_Draw_Fill_call, draw_no_fill),
    RV_HOOK_FILTER(RV_SITE_GeniusSliderView_Draw_Icon_call, draw_symbol),
    RV_HOOK_FILTER(RV_SITE_GeniusSliderView_Draw_Knob_call, draw_thumb),
};

/* All of the hooks, or none. */
int glass_bind(const struct rv_hook *hooks, unsigned count, int bound, int wanted)
{
    unsigned done = bound ? count : 0;
    while (wanted && done < count && rv_hook_bind(self, &hooks[done]) == RV_OK)
        done++;
    int all = wanted && done == count;
    while (!all && done)
        rv_hook_unbind(self, &hooks[--done]);
    return all;
}

void glass_follow(void)
{
    if (choice == GLASS_THEME)
        memcpy(used, theme, sizeof used);
    else if (choice == GLASS_ON)
        memcpy(used, glass_defaults[style_dark()], sizeof used);
    else
        memset(used, 0, sizeof used);
    int wants_lists =
        glass_pane(RVT_GLASS_QUICK_SCROLL) || glass_pane(RVT_GLASS_SEARCH);
    int wants_flow = glass_pane(RVT_GLASS_COVER_FLOW) != NULL;
    int wants_playing = glass_pane(RVT_GLASS_NOW_PLAYING) != NULL;
    if ((wants_flow || wants_playing || wants_lists) && !glass) {
        glass = rv_alloc(self, sizeof *glass);
        if (glass)
            memset(glass, 0, sizeof *glass);
    }
    flow_bound =
        glass_bind(flow_hooks, RV_COUNT(flow_hooks), flow_bound, wants_flow && glass);
    playing_bound = glass_bind(playing_hooks, RV_COUNT(playing_hooks), playing_bound,
                               wants_playing && glass);
    if (!flow_bound)
        place_title(TITLE_LEFT);
    int lists_bound = glass_lists_follow(wants_lists && glass);
    if (!playing_bound)
        place_controls(0);
    if (glass)
        glass->shape_of = NULL;               /* the accent may be another */
    lines[0].covers = lines[1].covers = NULL; /* and the font */
    if (!flow_bound && !playing_bound && !lists_bound) {
        rv_free(self, glass);
        glass = NULL;
    }
}
