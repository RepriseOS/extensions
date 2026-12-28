/* SPDX-License-Identifier: GPL-3.0-only */

/* Album Glow: light in the colours along the edges of a cover on the background behind
 * it, in Cover Flow and in Now Playing. A light background gets an even tint of the
 * main colour. The firmware clears its picture and draws the covers into it; the glow is
 * painted in between. In Cover Flow the colours are a mix of the covers near the middle
 * by their distance to it, so they move with the covers.
 *
 * Based on RevisionOS Ambient Art by 0xAu (github.com/aurelian-th/ipod-things). */

#include "../shared/cover_ground.h"
#include "../shared/scratch.h"
#include "ext.h"
#include "glow.h"
#include "osos-2.0.5.h"
#include "reflection.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

rv_extension_handle self;

enum { KEY_NOW_PLAYING = 1, KEY_COVER_FLOW, KEY_ONLY_DARK };

enum {
    NEAR = 55 << 16, /* the distance of the next cover: it gives no colour */
    KNOWN = 8,       /* covers whose colour is kept */
    SAMPLES = 16,
    LEFT = 43 << 16, /* how far a cover moves to its place in Now Playing */
    MOVED = 64,      /* the steps of that way */
};

/* What a frame's glow is made in. */
struct room {
    struct glow_map map;
    struct glow_shape shape;
};
static struct scratch scratch;
static struct room *room; /* from the last call of paint on */

/* By screen: Now Playing, Cover Flow. The light on the floor of Cover Flow starts behind
 * the cover, so that it is weaker. The other covers hide the left and right edges. */
static const struct glow_light lights[2] = {
    {.left = 10,
     .top = 36,
     .right = 146,
     .bottom = 150,
     .side = 120,
     .above = 80,
     .below = 80,
     .full = 175,
     .blend = 42,
     .rows = 256},
    {.left = 96,
     .top = 40,
     .right = 224,
     .bottom = 130,
     .side = 240,
     .above = 70,
     .below = 96,
     .full = 190,
     .blend = 65},
};

/* By screen: how much of the colour a light background gets, of 256. These are 10 % and
 * 20 %. The covers hide most of the background in Cover Flow. */
static const uint8_t tints[2] = {26, 51};

static int only_dark; /* the setting */

/* The light on the way from Cover Flow to Now Playing. */
static void move_light(struct glow_light *light, int moved)
{
    const int16_t *from = (const int16_t *)&lights[1],
                  *to = (const int16_t *)&lights[0];
    for (unsigned i = 0; i < sizeof *light / sizeof *from; i++)
        ((int16_t *)light)[i] = (int16_t)(from[i] + (to[i] - from[i]) * moved / MOVED);
}

static uint16_t background;
static uint8_t tint[3]; /* of a light background */

static void paint_tint(uint16_t *picture, int column, int row, int count)
{
    uint32_t pixel = (uint32_t)(tint[0] >> 3 << 11 | tint[1] >> 2 << 5 | tint[2] >> 3);
    glow_fill_squares(picture, pixel * 0x10001, column, row, count);
}

static void paint_glow(uint16_t *picture, int column, int row, int count)
{
    glow_paint_squares(picture, &room->map, background, column, row, count);
}

/* Whether Firmware Fixes paints where the covers leave the background open. */
static int paint_later(cover_ground_fn *with)
{
    const struct cover_ground_service *ground =
        (rv_extension_service)(COVER_GROUND_EXTENSION);
    return ground && ground->id == COVER_GROUND_ID && ground->paint_with(with);
}

/* `moved` of MOVED is how far the cover is on its way to Now Playing. */
static void paint(uint16_t *picture, int in_cover_flow, int moved,
                  const struct glow_colors *colors)
{
    static struct glow_light light;
    static int shape_of = -1; /* the `moved` that `light` and the shape are for */

    static struct {
        struct glow_colors colors;
        uint16_t background;
        uint8_t place, moved, made;
    } last; /* what the map was made from */

    background = picture[0];
    int dark = glow_is_dark(background);
    if (only_dark && !dark)
        return;
    if (!dark)
        moved = 0; /* the tint is the same everywhere */
    int fresh = !scratch.block;
    room = scratch_take(&scratch, sizeof *room);
    if (!room)
        return; /* no glow this time */
    if (fresh) {
        memset(room, 0, sizeof *room);
        last.made = 0;
        shape_of = -1;
    }
    if (!last.made || last.background != background || last.place != in_cover_flow ||
        last.moved != moved ||
        (dark ? memcmp(&last.colors, colors, sizeof *colors)
              : memcmp(last.colors.main, colors->main, sizeof colors->main))) {
        last.made = 1;
        last.background = background;
        last.place = (uint8_t)in_cover_flow;
        last.moved = (uint8_t)moved;
        last.colors = *colors;
        if (!dark) {
            glow_tint(colors->main, background, tints[in_cover_flow], tint);
            glow_make_even_map(&room->map, background, tint);
        } else {
            if (shape_of != moved) {
                move_light(&light, moved);
                glow_make_shape(&room->shape, &light);
                shape_of = moved;
            }
            glow_make_map(&room->map, &light, &room->shape, background, colors);
        }
    }
    if (in_cover_flow && paint_later(dark ? paint_glow : paint_tint))
        ;
    else if (dark)
        glow_paint(picture, &room->map);
    else
        glow_fill(picture, tint);
    reflection_begin(picture, &room->map, background);
}

/* The colours of a cover's picture. The firmware loads other covers into the same
 * memory, so some of the pixels tell whether it is the same picture. */
static const struct glow_colors *cover_colors(const uint16_t *pixels, int width,
                                              int height, int stride)
{
    static struct {
        const uint16_t *pixels;
        uint32_t sum;
        struct glow_colors colors;
    } known[KNOWN];

    static unsigned oldest;
    uint32_t sum = 0;
    for (int i = 0; i < SAMPLES; i++)
        sum = sum * 31 + pixels[(2 * i + 1) * height / (2 * SAMPLES) * stride +
                                (i * 7 % SAMPLES * 2 + 1) * width / (2 * SAMPLES)];
    for (int i = 0; i < KNOWN; i++)
        if (known[i].pixels == pixels && known[i].sum == sum)
            return &known[i].colors;
    unsigned at = oldest++ % KNOWN;
    for (unsigned i = 0; i < KNOWN; i++)
        if (known[i].pixels == pixels)
            at = i;
    known[at].pixels = pixels;
    known[at].sum = sum;
    glow_pick(pixels, width, height, stride, &known[at].colors);
    return &known[at].colors;
}

/* The picture of a cover in Cover Flow is a texture. */
static const struct glow_colors *texture_colors(const uint8_t *renderer)
{
    const uint8_t *artwork =
        RV_FIELD(renderer, ArtworkRenderer_front_texture, const uint8_t *);
    uint8_t *context = eglGetCurrentContext();
    uint32_t name = artwork ? RV_FIELD(artwork, ArtworkTexture_name, uint32_t) : 0;
    if (!name || !context)
        return NULL;
    /* This would make a texture for a name it does not know. */
    const uint8_t *texture =
        GLTextureMap_GetOrCreate(context + GLContext_textures, name);
    const uint16_t *pixels = RV_FIELD(texture, GLTexture_texels, const uint16_t *);
    uint32_t width = RV_FIELD(texture, GLTexture_width_log2, uint32_t);
    uint32_t height = RV_FIELD(texture, GLTexture_height_log2, uint32_t);
    if (!pixels || width < 4 || height < 4 || width > 8 || height > 8)
        return NULL;
    return cover_colors(pixels, 1 << width, 1 << height, 1 << width);
}

static uint32_t draw_covers(const uint8_t *list, const void *next)
{
    enum { ALL = sizeof(struct glow_colors) };
    static struct glow_colors last;
    static int known;
    int near = 0;
    int32_t middle = 0;
    uint32_t weights = 0, sum[ALL] = {0};
    for (const uint8_t *cover = RV_FIELD(list, CoverFlowList_first, const uint8_t *);
         cover; cover = RV_FIELD(cover, CoverFlowCover_next, const uint8_t *)) {
        const uint8_t *renderer =
            RV_FIELD(cover, CoverFlowCover_renderer, const uint8_t *);
        const int32_t *place =
            renderer ? RV_FIELD(renderer, ArtworkRenderer_x, const int32_t *) : NULL;
        if (!place)
            continue;
        int32_t x = RV_FIELD(place, AnimationNode_value, int32_t);
        int32_t weight = (NEAR - (x < 0 ? -x : x)) >> 10;
        const uint8_t *colors =
            weight > 0 ? (const uint8_t *)texture_colors(renderer) : NULL;
        if (weight > 0) {
            near++;
            middle = RV_FIELD(cover, CoverFlowCover_place, int32_t) ? 0 : x;
        }
        if (!colors)
            continue;
        weights += (uint32_t)weight;
        for (int c = 0; c < ALL; c++)
            sum[c] += (uint32_t)weight * colors[c];
    }
    for (int c = 0; weights && c < ALL; c++)
        ((uint8_t *)&last)[c] = (uint8_t)(sum[c] / weights);
    known |= weights != 0;
    /* The middle cover alone and left of its place is on its way to Now Playing or back.
     * While the covers scroll there is another one near, or the one that leaves is not
     * the middle one any more. */
    int moved = near == 1 && middle < 0 ? -middle / (LEFT / MOVED) : 0;
    void *picture = NULL;
    GameGraphics_GetCurrentPixelBuffer(&picture);
    if (picture && known)
        paint(picture, 1, moved < MOVED ? moved : MOVED, &last);
    uint32_t result = rv_hook_next(next, (uint32_t)list, 0, 0, 0, 0, 0);
    reflection_end();
    return result;
}

static uint8_t *now_playing_view; /* inside its draw */

static uint32_t draw_view(uint32_t view, uint32_t context, uint32_t clip,
                          const void *next)
{
    now_playing_view = (uint8_t *)view;
    uint32_t result = rv_hook_next(next, view, context, clip, 0, 0, 0);
    now_playing_view = NULL;
    return result;
}

static uint32_t draw_now_playing(uint32_t renderer, const void *next)
{
    const uint8_t *image =
        now_playing_view ? GLAlbumArtView_GetImage(now_playing_view) : NULL;
    void *picture = NULL;
    if (image && RV_FIELD(image, Bitmap_format, uint16_t) == BMapFormat_RGB565) {
        const int32_t *view = &RV_FIELD(now_playing_view, View_bounds, int32_t);
        const int32_t *bounds = &RV_FIELD(image, Bitmap_bounds, int32_t);
        const uint16_t *pixels = RV_FIELD(image, Bitmap_pixels, const uint16_t *);
        int width = bounds[3] - bounds[1], height = bounds[2] - bounds[0];
        if (pixels && width >= SAMPLES && height >= SAMPLES &&
            view[2] - view[0] == GLOW_HEIGHT && view[3] - view[1] == GLOW_WIDTH)
            GameGraphics_GetCurrentPixelBuffer(&picture);
        if (picture)
            paint(picture, 0, MOVED,
                  cover_colors(pixels, width, height,
                               (int)RV_FIELD(image, Bitmap_stride, uint32_t) / 2));
    }
    uint32_t result = rv_hook_next(next, renderer, 0, 0, 0, 0, 0);
    reflection_end();
    return result;
}

static const struct rv_hook flow_hook =
    RV_HOOK_FILTER(RV_SITE_CoverFlowView_DrawList_call, draw_covers);
/* Before Appearance, which draws its flat cover in place of the firmware's. */
static const struct rv_hook playing_hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_GLAlbumArtView_Draw_slot, draw_view, -10),
    RV_HOOK_FILTER_AT(RV_SITE_AlbumArt_RendererDraw_call, draw_now_playing, -10),
};

static void follow(const struct rv_hook *hooks, unsigned count, unsigned *bound,
                   int wanted)
{
    while (wanted && *bound < count && rv_hook_bind(self, &hooks[*bound]) == RV_OK)
        ++*bound;
    while (*bound && (!wanted || *bound < count))
        rv_hook_unbind(self, &hooks[--*bound]);
}

static void follow_settings(int playing, int flow)
{
    static unsigned playing_bound, flow_bound;
    reflection_follow(playing || flow);
    follow(playing_hooks, RV_COUNT(playing_hooks), &playing_bound, playing);
    follow(&flow_hook, 1, &flow_bound, flow);
}

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_NOW_PLAYING, RV_TEXT(now_playing), 1),
    RV_SETTING_BOOL(KEY_COVER_FLOW, RV_TEXT(cover_flow), 1),
    RV_SETTING_BOOL(KEY_ONLY_DARK, RV_TEXT(dark_only), 0),
};

static void setting_changed(uint16_t key)
{
    (void)key;
    only_dark = rv_setting_get_int(self, KEY_ONLY_DARK);
    follow_settings(rv_setting_get_int(self, KEY_NOW_PLAYING),
                    rv_setting_get_int(self, KEY_COVER_FLOW));
}

static const struct rv_row rows[] = {
    RV_ROW_SETTING(RV_TEXT(now_playing), KEY_NOW_PLAYING),
    RV_ROW_SETTING(RV_TEXT(cover_flow), KEY_COVER_FLOW),
    RV_ROW_SETTING(RV_TEXT(dark_only), KEY_ONLY_DARK),
};

#define GLOW_PANE(caption_)                                                            \
    {.caption = RV_TEXT(caption_), .bitmap = RV_BITMAP("settings-album-glow")}
static const struct rv_pane panes[] = {
    GLOW_PANE(behind_the_cover),
    GLOW_PANE(behind_the_cover),
    GLOW_PANE(no_glow_in_light_mode),
};

static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("album-glow", RV_TEXT(album_glow), rows, panes),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_BRIGHTNESS,
                  RV_ROW_PUSH(RV_TEXT(album_glow), "album-glow"), .host = "appearance",
                  .host_screen = "appearance", .host_after = "cover-corners",
                  .pane = &panes[0]),
};

static void unload(void)
{
    follow_settings(0, 0);
    scratch_drop(&scratch);
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    .service = &reflection_lift,
    RV_SETTINGS(settings),
    .unload = unload,
    .setting_changed = setting_changed,
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
