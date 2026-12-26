/* SPDX-License-Identifier: GPL-3.0-only */

/* Now Playing and Cover Flow set the background of their GL picture when they open,
 * and make a cover's reflection, which fades to it, when they load the cover. Dark
 * Mode on Auto changes the look while one of them is open. Both then get the new
 * background, and the reflections are made again. */

#include "cover_background.h"
#include "osos-2.0.5.h"
#include "render.h"
#include "rv_libc.h"
#include "rv_ui.h"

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

static void remake_reflection(const uint8_t *renderer)
{
    struct picture cover, reflection;
    if (renderer &&
        texture_picture(
            RV_FIELD(renderer, ArtworkRenderer_front_texture, const uint8_t *),
            &cover) &&
        texture_picture(
            RV_FIELD(renderer, ArtworkRenderer_reflection_texture, const uint8_t *),
            &reflection) &&
        reflection.width == cover.width && reflection.height <= cover.height)
        ArtworkReflection_GenerateRGB565(&reflection, &cover);
}

/* A draw of the album art view with a cover clears its picture first. */
void cover_background_view(const uint8_t *view)
{
    static uint8_t drawn[4]; /* the background of the last draw */
    uint8_t color[4];
    render_background(color);
    if (!memcmp(color, drawn, sizeof color))
        return;
    memcpy(drawn, color, sizeof color);
    set_background(color);
    const uint8_t *animation =
        RV_FIELD(view, GLAlbumArtView_animation, const uint8_t *);
    if (animation)
        remake_reflection(
            RV_FIELD(animation, GLAlbumArtAnimation_renderer, const uint8_t *));
}

/* Cover Flow draws no frame while its covers rest, until CoverFlowView_redraw is set.
 * The firmware clears it again. */
void cover_background_flow(void)
{
    void *root = UI_GetRootView();
    uint8_t *view = root ? View_FindViewById(root, RES_CoverFlow_GLESView) : NULL;
    const uint8_t *cover =
        view ? RV_FIELD(view, CoverFlowView_list + CoverFlowList_first, const uint8_t *)
             : NULL;
    if (!cover)
        return;
    uint8_t color[4];
    render_background(color);
    set_background(color);
    for (; cover; cover = RV_FIELD(cover, CoverFlowCover_next, const uint8_t *))
        remake_reflection(RV_FIELD(cover, CoverFlowCover_renderer, const uint8_t *));
    RV_FIELD(view, CoverFlowView_redraw, uint8_t) = 1;
}
