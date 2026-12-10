/* SPDX-License-Identifier: GPL-3.0-only */

#include "glyph_cache.h"
#include "metadata_draw.h"
#include "osos-2.0.5.h"

enum { MAX_FONT_SIZE = 80 };

static uintptr_t method(void *object, uint32_t offset)
{
    return RV_FIELD(RV_FIELD(object, 0, void *), offset, uintptr_t);
}

static void seed_codepoints(void *set)
{
    for (uint32_t cp = HEBREW_FIRST; cp <= HEBREW_LAST; ++cp) {
        if (!hebrew_glyph_lookup(cp, 0))
            continue;
        char utf8[] = {(char)(0xc0 | (cp >> 6)), (char)(0x80 | (cp & 0x3f)), 0};
        BitSet_AddUtf8(set, utf8);
    }
}

bool rtl_append_hebrew_glyphs(void)
{
    void *list = (void *)FontCache_Instance[2];
    if (!list)
        return false;
    uint32_t count = RV_FIELD(list, Array_count, uint32_t);
    for (uint32_t i = 0; i < count; ++i) {
        void *entry = NULL;
        if (!((int (*)(void *, int, void *))method(list, Array_get_method))(
                list, (int)i, &entry) ||
            !entry || RV_FIELD(entry, ScaledFontEntry_size, int16_t) > MAX_FONT_SIZE)
            continue;
        void *font = RV_FIELD(entry, ScaledFontEntry_font, void *);
        if (!font || !((int (*)(void *))method(font, Font_uses_glyph_set_method))(font))
            continue;
        ((void (*)(void *))method(font, Font_open_method))(font);
        void *set = ((void *(*)(void *))method(font, Font_glyph_set_method))(font);
        if (!set)
            continue;
        seed_codepoints(set);
        uint32_t built = 0;
        ((int (*)(void *, uint32_t, uint32_t *))method(font, Font_build_glyphs_method))(
            font, GlyphStrikeKind_Append, &built);
    }
    FontCache_BuildAllGlyphs(GlyphStrikeKind_Append);
    return true;
}
