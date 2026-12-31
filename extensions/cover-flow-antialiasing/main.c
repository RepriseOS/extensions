/* SPDX-License-Identifier: GPL-3.0-only */

/* Cover Flow draws the slanted edges of its covers in steps. Apple blends them
 * only once the covers stand still, at fixed places on the screen. This blends
 * them in each frame where the covers are. Apple's two passes stay out.
 *
 * It also has Firmware Fixes draw soft pictures on the turned covers. Without
 * Firmware Fixes the pictures stay as Apple draws them. */

#include "cover_edges.h"
#include "../shared/cover_curve.h"
#include "../shared/cover_flow_memory.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_sites.h"
#include "rv_ui.h"

enum {
    DEPTH_FAR = 32767,
    SOFT_SHIFT = 9,   /* COVER_SOFTEST with the sides 2 units apart */
    DEPTH_16_BIT = 0, /* GameSurface_depth_mode */
    /* Inside Appearance, which filters the same calls at 0, and around the tiles of
     * Firmware Fixes at 20. */
    INSIDE_CORNERS = 5,
};

/* NULL outside Cover Flow and without free memory. Apple blends the edges then. */
static struct {
    struct edge_cover covers[EDGE_COVERS];
    uint16_t nearest[EDGE_WIDTH];
} *memory;

static int count, drawing;

/* From Firmware Fixes, NULL without it. */
static const struct cover_ground_service *ground;

/* From Appearance, NULL without it. An Appearance too old to give its curve can have
 * drawn round corners all the same. */
static const struct cover_curve_service *curve;
static int corners_known;

_Static_assert((int)EDGE_CURVE_SIDE == (int)COVER_CURVE_SIDE, "steps of the curve");

static void find_services(void)
{
    ground = (rv_extension_service)(COVER_GROUND_EXTENSION);
    if (ground && ground->id != COVER_GROUND_ID)
        ground = NULL;
    curve = (rv_extension_service)(COVER_CURVE_EXTENSION);
    corners_known = !curve || curve->id == COVER_CURVE_ID;
    if (!corners_known)
        curve = NULL;
}

static void smooth(void)
{
    const uint8_t *context = GLContext_GetCurrent();
    if (!context)
        return;
    int32_t projection[16], viewport[4];
    glGetFixedv(GL_ProjectionMatrix, projection);
    glGetIntegerv(GL_Viewport, viewport);
    const uint8_t *tile = RV_FIELD(context, GLContext_tile, const uint8_t *);
    const uint8_t *surface = RV_FIELD(tile, GLTile_surface, const uint8_t *);
    const struct edge_surface to = {
        .color = RV_FIELD(surface, GameSurface_pixels, uint16_t *),
        .depth = RV_FIELD(surface, GameSurface_depth, uint16_t *),
        .width = RV_FIELD(surface, GameSurface_width, int),
        .height = RV_FIELD(surface, GameSurface_height, int),
        .tiles = ground && ground->has_depths() ? ground : NULL,
        .nearest = memory->nearest,
    };
    const struct edge_view view = {
        .scale_x = (-projection[0] * (viewport[2] / 2) + 0x8000) >> 16,
        .scale_y = (-projection[5] * (viewport[3] / 2) + 0x8000) >> 16,
        .away = -projection[15],
        .depth_scale = (int32_t)(((int64_t)projection[14] * DEPTH_FAR) >> 16),
    };
    if (to.color && to.depth && view.depth_scale > 0 &&
        RV_FIELD(surface, GameSurface_depth_mode, uint8_t) == DEPTH_16_BIT &&
        viewport[2] == to.width && viewport[3] == to.height)
        cover_edges_smooth(&to, &view, memory->covers, count, corners_known);
}

static uint32_t draw_list(uint32_t list, const void *next)
{
    if (!memory)
        return rv_hook_next(next, list, 0, 0, 0, 0, 0);
    count = 0;
    find_services();
    drawing = 1;
    uint32_t result = rv_hook_next(next, list, 0, 0, 0, 0, 0);
    drawing = 0;
    if (curve)
        curve->blend();
    if (count)
        smooth();
    return result;
}

/* The corners: both upper ones, then both lower ones, x, y and z each. The texels of
 * a cover that faces the viewer fit the pixels. Those of a turned one do not: it gets
 * a soft picture, which turns sharp together with the cover. The firmware picks another
 * filter for the turned covers at rest. They keep the soft picture there. */
static uint32_t draw_cover(uint32_t mesh, const void *next)
{
    struct edge_cover *cover = NULL;
    if (drawing && count < EDGE_COVERS) {
        const uint8_t *renderer = (const uint8_t *)mesh - ArtworkRenderer_cover_mesh;
        const int32_t *points = RV_FIELD(renderer + ArtworkRenderer_cover_points,
                                         GLVertexArray_data, const int32_t *);
        cover = &memory->covers[count++];
        for (int i = 0; i < 2; i++, points += 3) {
            cover->x[i] = points[0];
            cover->upper[i] = points[1];
            cover->z[i] = points[2];
            cover->lower[i] = points[6 + 1];
        }
        int32_t apart = cover->z[0] - cover->z[1];
        int soft = (apart < 0 ? -apart : apart) >> SOFT_SHIFT;
        if (ground)
            ground->soften(soft < COVER_SOFTEST ? soft : COVER_SOFTEST);
    }
    uint32_t result = rv_hook_next(next, mesh, 0, 0, 0, 0, 0);
    if (cover) {
        if (ground)
            ground->soften(0);
        cover->drops = curve ? curve->drops() : NULL;
    }
    return result;
}

/* GLAlbumArtAnimation_RenderCover calls the first one outside Cover Flow's list and
 * keeps it. */
static uint32_t apple_center(uint32_t buffer, const void *next)
{
    return drawing ? 0 : rv_hook_next(next, buffer, 0, 0, 0, 0, 0);
}

static uint32_t apple_side(uint32_t buffer, uint32_t place, const void *next)
{
    return drawing ? 0 : rv_hook_next(next, buffer, place, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_DrawList_call, draw_list, INSIDE_CORNERS),
    RV_HOOK_FILTER_AT(RV_SITE_ArtworkRenderer_Draw_Cover_call, draw_cover,
                      INSIDE_CORNERS),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowEdges_SmoothCenter_entry, apple_center,
                      INSIDE_CORNERS),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowEdges_SmoothSide_entry, apple_side,
                      INSIDE_CORNERS),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
};

static void set_memory(void *block)
{
    memory = block;
}

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    cover_flow_memory_start(handle, sizeof *memory, set_memory);
    return &extension;
}
