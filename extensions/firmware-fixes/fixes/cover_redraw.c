/* SPDX-License-Identifier: GPL-3.0-only */

/* The Now Playing cover view spans the whole screen. Every change on the
 * screen draws the cover again, such as a step of a scrolling title. Outside a
 * transition the view renders to a display layer of its own, which keeps its
 * picture. A new cover invalidates all of the view, so a smaller clip means
 * something else changed, and the draw is left out.
 *
 * These draws with a smaller clip still run: the first on a new layer, those
 * within half a second of a full one, in which the cover may still move, one
 * that comes more than 1.5 seconds after the draw before it, and in a series
 * the first after two seconds without a cover drawn. Apple's code can give the
 * layer empty buffers without a sign the view sees. */

#include "../fix.h"
#include "osos-2.0.5.h"
#include "rv_system.h"

enum { SETTLE_US = 500000, SERIES_US = 1500000, REFRESH_US = 2000000 };

/* The view whose layer has its picture, when it was last drawn, when all of it
 * was, and when a draw was last asked for. */
static const void *drawn;
static uint32_t drawn_at, drawn_full_at, asked_at;

/* Whether clip leaves out some of the visible part of the view, which is the
 * part inside the visible part of its parent. The rects are top, left, bottom,
 * right. */
static int is_partial(void *view, const int32_t *clip)
{
    int32_t area[4];
    View_GetWindowBounds(view, area);
    const uint8_t *parent = RV_FIELD(view, View_parent, const uint8_t *);
    if (parent) {
        const int32_t *outer = (const int32_t *)(parent + CompositeView_visible_bounds);
        for (int i = 0; i < 2; i++) {
            if (area[i] < outer[i])
                area[i] = outer[i];
            if (area[i + 2] > outer[i + 2])
                area[i + 2] = outer[i + 2];
        }
    }
    return clip[0] > area[0] || clip[1] > area[1] || clip[2] < area[2] ||
           clip[3] < area[3];
}

static void on_draw(void *view, void *context, const int32_t *clip, const void *next)
{
    int own_layer = !RV_FIELD(view, GLAlbumArtView_composite_copy, uint8_t) &&
                    !RV_FIELD(view, GLAlbumArtView_composite_buffer, uint8_t);
    uint32_t now = rv_clock_us();
    int partial = is_partial(view, clip);
    int series = now - asked_at < SERIES_US;
    asked_at = now;
    if (own_layer && drawn == view && partial && series &&
        now - drawn_at < REFRESH_US && now - drawn_full_at >= SETTLE_US)
        return;
    rv_hook_next(next, (uint32_t)view, (uint32_t)context, (uint32_t)clip, 0, 0, 0);
    if (drawn != view || !partial)
        drawn_full_at = now;
    drawn =
        own_layer && RV_FIELD(view, GLAlbumArtView_cover_loaded, uint8_t) ? view : NULL;
    drawn_at = now;
}

static void on_own_layer(void *view, const void *next)
{
    drawn = NULL;
    rv_hook_next(next, (uint32_t)view, 0, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_GLAlbumArtView_Draw_slot, on_draw),
    RV_HOOK_FILTER(RV_SITE_GLAlbumArtView_UseOwnLayer_slot, on_own_layer),
};

const struct fix cover_redraw = FIX(hooks);
