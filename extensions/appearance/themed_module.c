/* SPDX-License-Identifier: GPL-3.0-only */

/* The themed module: the colours and artwork of a look other than Apple's. It has the
 * bitmap catalog, the pack's colours, the draw hooks, the index of the look's bitmaps
 * for extensions with the provider that reads them, and the reader of theme files. */

#include "ext.h"
#include "assets.h"
#include "catalog.h"
#include "cover_background.h"
#include "osos-2.0.5.h"
#include "render.h"
#include "rv_ui.h"
#include "selection_bar.h"
#include "services.h"
#include "style.h"
#include "theme.h"
#include "tint.h"
#include <stddef.h>

rv_extension_handle self;
const struct main_service *main_module;
struct style_state *style_state;

#define OPAQUE 0xff000000u

static rv_color argb(const uint8_t *color)
{
    return OPAQUE | (uint32_t)color[0] << 16 | (uint32_t)color[1] << 8 | color[2];
}

/* The canvas roles main hands to the core. */
static rv_color canvas_roles[RV_COLOR_ROLE_COUNT];

static void apply_roles(void)
{
    uint8_t bar[3][4];
    if (!style_not_stock()) {
        main_module->pages_colors(NULL);
        return;
    }
    canvas_roles[RV_COLOR_ROLE_BACKGROUND] = argb(style_color(RVT_ROLE_BACKGROUND));
    canvas_roles[RV_COLOR_ROLE_TEXT] = argb(style_color(RVT_ROLE_TEXT));
    canvas_roles[RV_COLOR_ROLE_HIGHLIGHT] = argb(style_color(RVT_ROLE_SELECTION));
    canvas_roles[RV_COLOR_ROLE_HIGHLIGHT_TEXT] = argb(style_color(RVT_ROLE_ON_ACCENT));
    canvas_roles[RV_COLOR_ROLE_DIM] = argb(style_color(RVT_ROLE_DIM));
    canvas_roles[RV_COLOR_ROLE_PARAGRAPH] = argb(style_color(RVT_ROLE_PARAGRAPH));
    canvas_roles[RV_COLOR_ROLE_ACCENT_TEXT] = argb(style_color(RVT_ROLE_ACCENT_TEXT));
    canvas_roles[RV_COLOR_ROLE_FILL] = argb(style_color(RVT_ROLE_FILL));
    canvas_roles[RV_COLOR_ROLE_SEPARATOR] = argb(style_color(RVT_ROLE_SEPARATOR));
    canvas_roles[RV_COLOR_ROLE_ACCENT_WASH] = argb(style_color(RVT_ROLE_ACCENT_WASH));
    /* The bar the lists get: the look's stops, or the stock ones when the
     * stock bar stays. The RAM renderer draws no bottom line. */
    if (style_selection_bar(bar)) {
        canvas_roles[RV_COLOR_ROLE_SELECTION_TOP_LINE] = argb(bar[2]);
        canvas_roles[RV_COLOR_ROLE_SELECTION_START] = argb(bar[0]);
        canvas_roles[RV_COLOR_ROLE_SELECTION_END] =
            canvas_roles[RV_COLOR_ROLE_SELECTION_BOTTOM_LINE] = argb(bar[1]);
    } else {
        canvas_roles[RV_COLOR_ROLE_SELECTION_TOP_LINE] =
            OPAQUE | SelectionBarColor_TopLine;
        canvas_roles[RV_COLOR_ROLE_SELECTION_START] =
            OPAQUE | SelectionBarColor_GradientStart;
        canvas_roles[RV_COLOR_ROLE_SELECTION_END] =
            OPAQUE | SelectionBarColor_GradientEnd;
        canvas_roles[RV_COLOR_ROLE_SELECTION_BOTTOM_LINE] =
            OPAQUE | SelectionBarColor_BottomLine;
    }
    main_module->pages_colors(canvas_roles);
}

/* Binding again after an accent change makes the core decode the pictures on
 * screen anew, so tinted extension bitmaps take the colour. */
static unsigned follow(void)
{
    unsigned failed = 0;
    apply_roles();
    if (!assets_bind())
        failed |= THEMED_ASSETS_HELD;
    if (!render_bind(style_not_stock()))
        failed |= THEMED_NO_MEMORY;
    selection_bar_apply();
    cover_background_follow();
    return failed;
}

static void restore(void)
{
    assets_release();
    assets_drop();
    render_bind(0);
    selection_bar_restore();
    main_module->pages_colors(NULL);
}

static void volume_changed(void)
{
    const struct look *active = &main_module->state->active;
    if (active->id[0] && !theme_file_matches(active->id, active->header_crc)) {
        assets_drop();
        assets_bind();
    }
}

static const struct themed_service service = {
    .catalog_count = catalog_count,
    .catalog_data = catalog_data,
    .catalog_size = catalog_size,
    .catalog_layout = catalog_layout,
    .catalog_argb = catalog_argb,
    .catalog_calendar_cell = catalog_calendar_cell,
    .style_set = style_set,
    .tint_refresh = tint_refresh,
    .tint_note_shades = tint_note_shades,
    .style_color = style_color,
    .color_mix = color_mix,
    .tint_each_pixel = tint_each_pixel,
    .assets_reserve = assets_reserve,
    .assets_commit = assets_commit,
    .assets_drop = assets_drop,
    .background = render_background,
    .view = cover_background_view,
    .before = cover_background_before,
    .follow = follow,
    .restore = restore,
    .volume_changed = volume_changed,
    .theme_open = theme_open,
    .theme_header = theme_header,
    .pack_place = look_pack_place,
    .header_place = look_header_place,
    .theme_count = theme_count,
    .theme_scan = theme_scan,
    .theme_font = theme_font_place,
};

RV_DESCRIPTOR(module, .service = &service);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    style_state = main_module->style;
    return &module;
}
