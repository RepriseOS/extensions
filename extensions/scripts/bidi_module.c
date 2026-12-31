/* SPDX-License-Identifier: GPL-3.0-only */

/* The bidi module: right-to-left text in visual order and the outlines, for
 * main, and the glyphs Apple's fonts take from the outlines. */

#include "bidi.h"
#include "bidi_service.h"
#include "font_glyphs.h"
#include "rv_api.h"
#include "rv_sites.h"
#include "rv_ui.h"

static rv_extension_handle self;

void *bidi_allocate(size_t bytes)
{
    return rv_alloc(self, bytes);
}

void bidi_free(void *block)
{
    if (block)
        rv_free(self, block);
}

static const struct bidi_service service = {bidi_visual, bidi_starts_rtl,
                                            bidi_skip_cluster, outlines_load,
                                            outlines_keep,     outlines_loaded,
                                            outlines_glyph};

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphIndex_slot, font_glyphs_index),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphMetrics_slot, font_glyphs_metrics),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_RenderGlyph_slot, font_glyphs_render),
};

static const struct rv_descriptor module = {
    .size = sizeof module, RV_HOOKS(hooks), .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
