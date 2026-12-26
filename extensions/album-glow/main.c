/* SPDX-License-Identifier: GPL-3.0-only */

/* Album Glow: light in the main colour of a cover on the background behind it, in
 * Cover Flow and in Now Playing. A light background gets an even tint. The firmware
 * clears its picture and draws the covers into it; the glow is painted in between. In
 * Cover Flow the colour is a mix of the covers near the middle by their distance to it,
 * so it moves with the covers.
 *
 * Based on RevisionOS Ambient Art by 0xAu (github.com/aurelian-th/ipod-things). */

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
};

static struct glow_ramp ramp;
static struct glow_shape shape;
static const struct glow_light *shape_of; /* what `shape` was made from */

/* By screen: Now Playing, Cover Flow. The light on the floor of Cover Flow starts behind
 * the cover, so that it is weaker. */
static const struct glow_light lights[2] = {
    {.left = 10,
     .top = 36,
     .right = 146,
     .bottom = 150,
     .side = 120,
     .above = 80,
     .below = 80,
     .full = 175},
    {.left = 96,
     .top = 40,
     .right = 224,
     .bottom = 130,
     .side = 240,
     .above = 70,
     .below = 96,
     .full = 190},
};

/* By screen: how much of the colour a light background gets, of 256. These are 10 % and
 * 20 %. The covers hide most of the background in Cover Flow. */
static const uint8_t tints[2] = {26, 51};
static const struct glow_light everywhere = {
    .right = GLOW_WIDTH, .bottom = GLOW_HEIGHT, .full = 255};

static int only_dark; /* the setting */

static void paint(uint16_t *picture, int in_cover_flow, const uint8_t rgb[3])
{
    static uint16_t ramp_background;
    static uint8_t ramp_peak[3];
    static int ramp_made;
    uint16_t background = picture[0];
    int dark = glow_is_dark(background);
    const struct glow_light *light = dark ? &lights[in_cover_flow] : &everywhere;
    if (only_dark && !dark)
        return;
    uint8_t peak[3];
    if (shape_of != light) {
        glow_make_shape(&shape, light);
        shape_of = light;
        ramp_made = 0;
    }
    if (!dark) {
        glow_tint(rgb, background, tints[in_cover_flow], peak);
        glow_fill(picture, peak);
        reflection_begin(picture, &shape, background, peak);
        return;
    }
    glow_peak(rgb, peak);
    if (!ramp_made || ramp_background != background ||
        memcmp(peak, ramp_peak, sizeof peak)) {
        glow_make_ramp(&ramp, background, peak, (shape.most * 255 >> 10) + 1);
        ramp_background = background;
        memcpy(ramp_peak, peak, sizeof peak);
        ramp_made = 1;
    }
    glow_paint(picture, &shape, &ramp);
    reflection_begin(picture, &shape, background, peak);
}

/* The colour of a cover's picture. The firmware loads other covers into the same
 * memory, so some of the pixels tell whether it is the same picture. */
static const uint8_t *cover_color(const uint16_t *pixels, int width, int height,
                                  int stride)
{
    static struct {
        const uint16_t *pixels;
        uint32_t sum;
        uint8_t rgb[3];
    } known[KNOWN];

    static unsigned oldest;
    uint32_t sum = 0;
    for (int i = 0; i < SAMPLES; i++)
        sum = sum * 31 + pixels[(2 * i + 1) * height / (2 * SAMPLES) * stride +
                                (i * 7 % SAMPLES * 2 + 1) * width / (2 * SAMPLES)];
    for (int i = 0; i < KNOWN; i++)
        if (known[i].pixels == pixels && known[i].sum == sum)
            return known[i].rgb;
    unsigned at = oldest++ % KNOWN;
    for (unsigned i = 0; i < KNOWN; i++)
        if (known[i].pixels == pixels)
            at = i;
    known[at].pixels = pixels;
    known[at].sum = sum;
    glow_pick(pixels, width, height, stride, known[at].rgb);
    return known[at].rgb;
}

/* The picture of a cover in Cover Flow is a texture. */
static const uint8_t *texture_color(const uint8_t *renderer)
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
    return cover_color(pixels, 1 << width, 1 << height, 1 << width);
}

static uint32_t draw_covers(const uint8_t *list, const void *next)
{
    static uint8_t last[3] = {90, 90, 90};
    uint32_t weights = 0, sum[3] = {0};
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
        const uint8_t *rgb = weight > 0 ? texture_color(renderer) : NULL;
        if (!rgb)
            continue;
        weights += (uint32_t)weight;
        for (int c = 0; c < 3; c++)
            sum[c] += (uint32_t)weight * rgb[c];
    }
    for (int c = 0; weights && c < 3; c++)
        last[c] = (uint8_t)(sum[c] / weights);
    void *picture = NULL;
    GameGraphics_GetCurrentPixelBuffer(&picture);
    if (picture)
        paint(picture, 1, last);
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
            paint(picture, 0,
                  cover_color(pixels, width, height,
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
}

static const struct rv_descriptor extension = {
    .size = sizeof extension,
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
