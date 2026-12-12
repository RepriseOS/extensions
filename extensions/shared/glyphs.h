/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "osos-2.0.5.h"
#include "rv_api.h"

/* UI_BuildFontGlyphs on 2.0.5 consumes one entry per incremental tick,
 * including skipped entries. Never recreate sets for fonts it has passed. */
static inline void preload_glyphs(void *preloader, int incremental, void *target,
                                  void (*add)(void *set))
{
    enum { Preloader_font_index = 0x11c };
    void *list = (void *)FontCache_Instance[2];
    if (!list)
        return;
    uint32_t first = RV_FIELD(preloader, Preloader_font_index, uint32_t);
    uint32_t count = RV_FIELD(list, Array_count, uint32_t);
    if (incremental && first < count)
        count = first + 1;
    for (uint32_t i = first; i < count; i++) {
        void *entry = NULL;
        if (!RV_METHOD(list, Array_get_method, int (*)(void *, int, void *))(list, (int)i, &entry) ||
            !entry || RV_FIELD(entry, ScaledFontEntry_size, int16_t) > 80)
            continue;
        void *font = RV_FIELD(entry, ScaledFontEntry_font, void *);
        if (!font || (target && font != target) ||
            !RV_METHOD(font, Font_uses_glyph_set_method, int (*)(void *))(font) ||
            !RV_METHOD(font, Font_open_method, int (*)(void *))(font))
            continue;
        void *set = RV_METHOD(font, Font_glyph_set_method, void *(*)(void *))(font);
        if (set)
            add(set);
    }
}
