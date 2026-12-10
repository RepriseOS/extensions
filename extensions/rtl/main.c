/* SPDX-License-Identifier: GPL-3.0-only */

#include "glyph_cache.h"
#include "hebrew_visual.h"
#include "metadata_draw.h"
#include "native_glyphs.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rtl.h"
#include "rv_ui.h"

enum { FIELD_BYTES = 768 };

static rv_extension_handle extension;
static uint32_t metadata_policy;
static int prepare_hebrew_ui;
static int hebrew_ready;
static int demand_started;
static int atlas_attempted;
static int append_attempted;
static int append_succeeded;
static uint32_t readiness_polls;
static uint32_t delayed_policy;

static void activate_after_demand(void *arg)
{
    (void)arg;
    void *model = UI_GetSelectionModel();
    if (!model || !SelectionModel_GlyphsReady(model)) {
        if (++readiness_polls <= 20)
            rv_timer_start(extension, 250, 0, activate_after_demand, NULL);
        return;
    }
    if (append_attempted)
        return;
    append_attempted = 1;
    if (!hebrew_ready) {
        if (atlas_attempted || !metadata_load_hebrew(extension))
            return;
        atlas_attempted = 1;
        hebrew_ready = 1;
    }
    if (rtl_append_hebrew_glyphs()) {
        append_succeeded = 1;
        metadata_policy = delayed_policy;
        rv_ui_redraw(extension);
    }
}

static void request_append(void)
{
    if (demand_started)
        return;
    demand_started = 1;
    rv_timer_start(extension, 1, 0, activate_after_demand, NULL);
}

/* The timer runs after the draw unwinds so glyph-cache changes happen
 * between draws. */
static void observe_metadata(const char *text)
{
    if (demand_started || !text || !(delayed_policy & RTL_METADATA_HEBREW) ||
        !hebrew_metadata_length(text, FIELD_BYTES))
        return;
    request_append();
}

static int hebrew_active(void)
{
    return hebrew_ready && (prepare_hebrew_ui || (metadata_policy & RTL_METADATA_HEBREW));
}

void *metadata_allocate(size_t bytes)
{
    return rv_alloc(extension, bytes);
}

void metadata_free(void *block)
{
    if (block)
        rv_free(extension, block);
}

/* TextView_DrawString reads this alignment byte before laying out the line. */
enum { TEXT_HORIZONTAL_ALIGNMENT = 0xe9, TEXT_ALIGN_RIGHT = 2 };
enum { MARQUEE_CACHE_BOUNDS = 0x44, MARQUEE_CYCLE_WIDTH = 0x58 };

/* The firmware lays out these strings after RVX has reordered them. Reuse
 * the native renderer for the shortened string, including its view styling. */
static const char *fit_right(void *graphics, char *display, int width)
{
    if (GraphicsContext_MeasureUtf8(graphics, display) <= width)
        return display;
    if (GraphicsContext_MeasureUtf8(graphics, "…") > width)
        return "";

    size_t remaining = strlen(display);
    char *start = display;
    do {
        char *suffix = (char *)metadata_skip_cluster(start, remaining);
        remaining -= suffix - start;
        start = suffix;
        memcpy(start - 3, "…", 3);
    } while (remaining && GraphicsContext_MeasureUtf8(graphics, start - 3) > width);
    return start - 3;
}

static uint32_t draw_hebrew_text(uint32_t view, uint32_t text, uint32_t style,
                                 const void *next)
{
    if (!hebrew_active()) {
        uint32_t result = rv_hook_next(next, view, text, style, 0, 0, 0);
        observe_metadata((const char *)(uintptr_t)text);
        return result;
    }

    char visual[FIELD_BYTES + 3];
    const char *logical = (const char *)(uintptr_t)text;
    const char *display = hebrew_visual_order(logical, visual + 3, FIELD_BYTES);
    if (display == logical)
        return rv_hook_next(next, view, text, style, 0, 0, 0);

    if (!(metadata_policy & RTL_METADATA_LEFT_ELLIPSIS) ||
        !metadata_starts_rtl(logical, FIELD_BYTES))
        return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);

    uint8_t *native = (void *)(uintptr_t)view;
    void *graphics = native + TextView_context;
    int32_t rect[4];
    View_GetLocalContentRect(native, rect);
    int width = rect[3] - rect[1];
    View_BindGraphicsContext(native, graphics);
    if (width <= 0 || GraphicsContext_MeasureUtf8(graphics, display) <= width)
        return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);

    display = fit_right(graphics, visual + 3, width);
    uint8_t alignment = native[TEXT_HORIZONTAL_ALIGNMENT];
    native[TEXT_HORIZONTAL_ALIGNMENT] = TEXT_ALIGN_RIGHT;
    uint32_t result = rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);
    native[TEXT_HORIZONTAL_ALIGNMENT] = alignment;
    return result;
}

/* A native marquee stores the logical string for change detection and a separate
 * string per cached line. Only the line's rasterizer needs visual order. */
static RV_ARM uint32_t prepare_marquee_line(uint32_t string, const void *next)
{
    uint32_t original = rv_hook_next(next, string, 0, 0, 0, 0, 0);
    if (!hebrew_active()) {
        observe_metadata((const char *)(uintptr_t)original);
        return original;
    }

    char visual[FIELD_BYTES];
    if (hebrew_visual_order((const char *)(uintptr_t)original, visual, sizeof(visual)) != visual)
        return original;
    NativeString_AssignUtf8((void *)(uintptr_t)string, visual);
    return rv_hook_next(next, string, 0, 0, 0, 0, 0);
}

struct marquee_draw {
    uint32_t graphics;
    int32_t bounds[4];
    uint32_t redrawn_cache;
    int draw_ellipsis;
};

static struct marquee_draw *rtl_marquee;

static uint32_t draw_marquee(uint32_t view, uint32_t text, uint32_t style, const void *next)
{
    if (!hebrew_active()) {
        uint32_t result = rv_hook_next(next, view, text, style, 0, 0, 0);
        observe_metadata((const char *)(uintptr_t)text);
        return result;
    }

    uint8_t *native = (void *)(uintptr_t)view;
    const char *logical = (const void *)(uintptr_t)text;
    struct marquee_draw draw = {.graphics = view + TextView_context};
    struct marquee_draw *previous = rtl_marquee;
    rtl_marquee = NULL;

    if ((metadata_policy & RTL_METADATA_SCROLL_FROM_RIGHT) &&
        metadata_starts_rtl(logical, FIELD_BYTES) &&
        hebrew_metadata_length(logical, FIELD_BYTES)) {
        View_GetLocalContentRect(native, draw.bounds);
        rtl_marquee = &draw;
    }
    uint32_t result = rv_hook_next(next, view, text, style, 0, 0, 0);
    rtl_marquee = previous;
    if (draw.draw_ellipsis)
        TextView_DrawString(native, logical, (void *)(uintptr_t)style);
    return result;
}

/* Start at the right edge of the visual line. Advance through the native
 * cycle in screen order, including its empty gap before the line repeats. */
static uint32_t blit_marquee(uint32_t graphics, uint32_t cache, uint32_t source,
                             uint32_t destination, const void *next, uint32_t alpha,
                             uint32_t mode)
{
    if (!rtl_marquee || rtl_marquee->graphics != graphics)
        return rv_hook_next(next, graphics, cache, source, destination, alpha, mode);

    const int32_t *bounds = (const void *)(uintptr_t)(cache + MARQUEE_CACHE_BOUNDS);
    const int32_t *src = (const void *)(uintptr_t)source;
    const int32_t *dst = (const void *)(uintptr_t)destination;
    int32_t view_width = rtl_marquee->bounds[3] - rtl_marquee->bounds[1];
    int32_t cache_width = bounds[3] - bounds[1];
    int32_t cycle_width = *(const int32_t *)(uintptr_t)(cache + MARQUEE_CYCLE_WIDTH);
    int32_t offset = src[1] - bounds[1] - rtl_marquee->bounds[1];
    if (view_width <= 0 || cache_width <= view_width || cycle_width < cache_width ||
        offset < 0 || offset >= cycle_width || dst[1] != rtl_marquee->bounds[1] ||
        dst[3] != rtl_marquee->bounds[3])
        return rv_hook_next(next, graphics, cache, source, destination, alpha, mode);

    rtl_marquee->redrawn_cache = cache;
    if (offset == 0) {
        rtl_marquee->draw_ellipsis = 1;
        return 0;
    }

    int32_t start = offset + cache_width - view_width;
    if (start >= cycle_width)
        start -= cycle_width;
    int32_t visible = cache_width - start;
    if (visible > view_width)
        visible = view_width;
    if (visible > 0) {
        int32_t from[4] = {src[0], bounds[1] + start, src[2], bounds[1] + start + visible};
        int32_t to[4] = {dst[0], dst[1], dst[2], dst[1] + visible};
        rv_hook_next(next, graphics, cache, (uintptr_t)from, (uintptr_t)to, alpha, mode);
    }

    int32_t repeat_at = cycle_width - start;
    if (repeat_at < view_width) {
        int32_t from[4] = {src[0], bounds[1], src[2], bounds[1] + view_width - repeat_at};
        int32_t to[4] = {dst[0], dst[1] + repeat_at, dst[2], dst[3]};
        rv_hook_next(next, graphics, cache, (uintptr_t)from, (uintptr_t)to, alpha, mode);
    }
    return 0;
}

static uint32_t blit_marquee_wrap(uint32_t graphics, uint32_t cache, uint32_t source,
                                  uint32_t destination, const void *next, uint32_t alpha,
                                  uint32_t mode)
{
    if (rtl_marquee && rtl_marquee->graphics == graphics && rtl_marquee->redrawn_cache == cache)
        return 0;
    return rv_hook_next(next, graphics, cache, source, destination, alpha, mode);
}

static uint32_t preload_hebrew(uint32_t preloader, uint32_t screen, const void *next)
{
    static const uint8_t music_fields[] = {0, 1, 2, 3, 5};
    if (prepare_hebrew_ui && !hebrew_ready && !atlas_attempted) {
        atlas_attempted = 1;
        if (metadata_load_hebrew(extension)) {
            hebrew_ready = 1;
            metadata_policy = delayed_policy;
        }
    }
    void *fields = (metadata_policy & RTL_METADATA_HEBREW) ? ImportGlyphFields_Get() : NULL;
    if (fields && hebrew_ready) {
        uint16_t codepoints[HEBREW_LAST - HEBREW_FIRST + 1];
        unsigned count = 0;
        for (unsigned codepoint = HEBREW_FIRST; codepoint <= HEBREW_LAST; ++codepoint)
            if (hebrew_glyph_lookup(codepoint, 0))
                codepoints[count++] = codepoint;
        for (unsigned i = 0; i < RV_COUNT(music_fields); ++i)
            ImportGlyphFields_AddUtf16(fields, music_fields[i], codepoints, count);
    }
    return rv_hook_next(next, preloader, screen, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_TextView_DrawString_entry, draw_hebrew_text),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_PrepareLine_GetUtf8_call, prepare_marquee_line),
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_AddScreenDefinition_call, preload_hebrew),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_slot, draw_marquee),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphIndex_slot, native_glyph_index),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphMetrics_slot, native_glyph_metrics),
    RV_HOOK_POINTER(RV_SITE_ScalableFont_RenderGlyph_slot, native_glyph_render),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyVisibleRect_call, blit_marquee),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyWrappedRect_call, blit_marquee_wrap),
};

void rtl_set_metadata_policy(uint32_t policy)
{
    delayed_policy = policy;
    if (append_succeeded)
        metadata_policy = policy;
    else
        metadata_policy = 0;
}

void rtl_prepare_hebrew_ui(void)
{
    prepare_hebrew_ui = 1;
    request_append();
}

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor, RV_HOOKS(hooks),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle self)
{
    extension = self;
    return &descriptor;
}
