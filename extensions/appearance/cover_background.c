/* SPDX-License-Identifier: GPL-3.0-only */

/* Now Playing and Cover Flow set the background of their GL picture when they open,
 * and make a cover's reflection, which fades to it, when they load the cover. Dark
 * Mode on Auto changes the look while one of them is open. Both then get the new
 * background, and the reflections are made again. An album without a cover has a copy
 * of the placeholder, which gets the new look's pixels. */

#include "cover_background.h"
#include "cover_corners.h"
#include "osos-2.0.5.h"
#include "render.h"
#include "rv_libc.h"
#include "rv_ui.h"

enum { COVER_BYTES = COVER_SIDE * COVER_SIDE * 2 };

/* The picture ArtworkReflection_GenerateRGB565 reads or writes. */
struct picture {
    void *pixels;
    uint16_t width, height;
};

/* The colour GL clears a picture to. */
static void set_background(const uint8_t *color)
{
    glClearColorx(render_fraction(color[0]), render_fraction(color[1]),
                  render_fraction(color[2]), render_fraction(255));
}

/* The pixels of a texture. 0 when it has none. */
static int texture_picture(const uint8_t *texture, struct picture *out)
{
    uint8_t *context = eglGetCurrentContext();
    uint32_t name = texture ? RV_FIELD(texture, ArtworkTexture_name, uint32_t) : 0;
    /* GLTextureMap_GetOrCreate would make a texture for a name it does not know. */
    if (!name || !context)
        return 0;
    const uint8_t *found = GLTextureMap_GetOrCreate(context + GLContext_textures, name);
    out->pixels = RV_FIELD(found, GLTexture_texels, void *);
    out->width = (uint16_t)(1u << RV_FIELD(found, GLTexture_width_log2, uint32_t));
    out->height = (uint16_t)(1u << RV_FIELD(found, GLTexture_height_log2, uint32_t));
    return out->pixels != NULL;
}

/* The pictures of a cover and its reflection. 0 unless both are loaded at the size of
 * a cover. */
static int cover_pictures(const uint8_t *flow_cover, struct picture *cover,
                          struct picture *reflection)
{
    const uint8_t *renderer =
        RV_FIELD(flow_cover, CoverFlowCover_renderer, const uint8_t *);
    return renderer &&
           texture_picture(
               RV_FIELD(renderer, ArtworkRenderer_front_texture, const uint8_t *),
               cover) &&
           texture_picture(
               RV_FIELD(renderer, ArtworkRenderer_reflection_texture, const uint8_t *),
               reflection) &&
           cover->width == COVER_SIDE && cover->height == COVER_SIDE &&
           reflection->width == COVER_SIDE && reflection->height <= COVER_SIDE;
}

static int look_changed; /* since the last draw of the album art view */

/* A draw of the album art view with a cover clears its picture first. The refresh
 * loads the cover again and makes its reflection. */
void cover_background_view(void *view)
{
    static uint8_t drawn[4]; /* the background of the last draw */
    uint8_t color[4];
    render_background(color);
    if (!look_changed && !memcmp(color, drawn, sizeof color))
        return;
    look_changed = 0;
    memcpy(drawn, color, sizeof color);
    set_background(color);
    GLAlbumArtView_Refresh(view);
}

/* The view of Cover Flow, while it is open and has covers. */
static uint8_t *flow_view_find(void)
{
    void *root = UI_GetRootView();
    uint8_t *view = root ? View_FindViewById(root, RES_CoverFlow_GLESView) : NULL;
    return view && RV_FIELD(view, CoverFlowView_list + CoverFlowList_first, void *)
               ? view
               : NULL;
}

static const uint8_t *first_cover(const uint8_t *view)
{
    return RV_FIELD(view, CoverFlowView_list + CoverFlowList_first, const uint8_t *);
}

static const uint8_t *next_cover(const uint8_t *cover)
{
    return RV_FIELD(cover, CoverFlowCover_next, const uint8_t *);
}

/* The picture of an album without a cover. Themes repaint it in place. */
static const uint8_t *placeholder_pixels(void)
{
    const uint8_t *bmap = ResourceService_GetResource(
        UI_GetResourceService(), Resource_BMap, RES_CoverFlow_Proxy_Image);
    return bmap ? bmap + BMap_payload : NULL;
}

/* The covers that show the placeholder, a bit for each by its place in the list. */
static uint32_t placeholders;

void cover_background_before(void)
{
    struct picture cover, reflection;
    const uint8_t *view = flow_view_find();
    const uint8_t *pixels = view ? placeholder_pixels() : NULL;
    placeholders = 0;
    if (!pixels)
        return;
    uint32_t bit = 1;
    for (const uint8_t *at = first_cover(view); at; at = next_cover(at), bit <<= 1)
        if (cover_pictures(at, &cover, &reflection) &&
            !memcmp(cover.pixels, pixels, COVER_BYTES))
            placeholders |= bit;
}

/* Cover Flow draws no frame while its covers rest, until CoverFlowView_redraw is set.
 * The firmware clears it again. */
void cover_background_follow(void)
{
    struct picture cover, reflection;
    uint8_t *view = flow_view_find();
    uint32_t marked = placeholders;
    placeholders = 0;
    look_changed = 1;
    if (!view)
        return;
    const uint8_t *pixels = marked ? placeholder_pixels() : NULL;
    uint8_t color[4];
    render_background(color);
    set_background(color);
    for (const uint8_t *at = first_cover(view); at; at = next_cover(at), marked >>= 1) {
        if (!cover_pictures(at, &cover, &reflection))
            continue;
        if (pixels && marked & 1)
            memcpy(cover.pixels, pixels, COVER_BYTES);
        ArtworkReflection_GenerateRGB565(&reflection, &cover);
    }
    RV_FIELD(view, CoverFlowView_redraw, uint8_t) = 1;
}
