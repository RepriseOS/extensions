/* SPDX-License-Identifier: GPL-3.0-only */

#include "glyph_cache.h"
#include "metadata_draw.h"
#include "native_glyphs.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

enum {
    MAX_FONT_SIZE = 80,
    SCALABLE_FONT_CACHE = 0x70,
    INDEX_CAPACITY = ATLAS_BOLD_INDEX + HEBREW_LAST - HEBREW_FIRST + 1,
};

struct glyph_indices {
    uint32_t capacity;
    uint32_t count;
    uint32_t *words;
};

_Static_assert(offsetof(struct glyph_indices, capacity) == BitSet_capacity &&
               offsetof(struct glyph_indices, count) == BitSet_count &&
               offsetof(struct glyph_indices, words) == BitSet_bits,
               "Native bitset layout changed");

static uintptr_t method(void *object, uint32_t offset)
{
    return RV_FIELD(RV_FIELD(object, 0, void *), offset, uintptr_t);
}

/* Apple's font builder consumes and clears its temporary codepoint set.
 * Pass a private index set to the strike cache so a background preload can
 * keep using the original set. The native cache locks strike publication. */
bool rtl_append_glyph_strikes(rv_extension_handle self)
{
    const size_t word_bytes = ((INDEX_CAPACITY + 31) / 32) * sizeof(uint32_t);
    uint32_t *words = rv_alloc(self, word_bytes);
    if (!words)
        return false;

    TaskMessage_PostBegin(TaskMessageClient_GlyphBuild, 0);
    bool built = false;
    void *list = (void *)FontCache_Instance[2];
    uint32_t count = list ? RV_FIELD(list, Array_count, uint32_t) : 0;
    for (uint32_t i = 0; i < count; ++i) {
        void *entry = NULL;
        if (!((int (*)(void *, int, void *))method(list, Array_get_method))(
                list, (int)i, &entry) ||
            !entry || RV_FIELD(entry, ScaledFontEntry_size, int16_t) > MAX_FONT_SIZE)
            continue;

        void *font = RV_FIELD(entry, ScaledFontEntry_font, void *);
        if (!font || RV_FIELD(font, 0, const void *) != ScalableFont_vtable)
            continue;
        void *cache = RV_FIELD(font, SCALABLE_FONT_CACHE, void *);
        if (!cache || !((int (*)(void *))method(font, Font_open_method))(font))
            continue;

        memset(words, 0, word_bytes);
        struct glyph_indices set = {.capacity = INDEX_CAPACITY, .words = words};
        for (uint32_t cp = HEBREW_FIRST; cp <= HEBREW_LAST; ++cp) {
            uint32_t index = rtl_atlas_index(font, cp);
            if (index)
                BitSet_Set(&set, index, 1);
        }
        if (set.count && GlyphCache_Build(cache, &set, GlyphStrikeKind_Append, 0))
            built = true;
    }
    TaskMessage_PostEndAfter(TaskMessageClient_GlyphBuild, 1000);
    rv_free(self, words);
    return built;
}
