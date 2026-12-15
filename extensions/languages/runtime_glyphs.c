/* SPDX-License-Identifier: GPL-3.0-only */

#include "runtime_glyphs.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include <stddef.h>

/* Add string IDs here when Apple inserts text at runtime and its glyph
 * pass misses characters. The Japanese compilation label needs 々. */
static const uint32_t runtime_strings[] = {
    RES_MediaLists_VariousArtists_String,
};

/* The next character of UTF-8 `text`; UINT32_MAX for a broken sequence.
 * Glyph sets end at U+FFFF. */
static const char *next_char(const char *text, uint32_t *c)
{
    uint8_t lead = (uint8_t)*text++;
    *c = UINT32_MAX;
    if (lead < 0x80) {
        *c = lead;
        return text;
    }
    if (lead < 0xc0 || lead >= 0xf8)
        return text;
    int extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    uint32_t value = lead & (0x3fu >> extra);
    for (; extra; extra--, text++) {
        if (((uint8_t)*text & 0xc0) != 0x80)
            return text;
        value = value << 6 | ((uint8_t)*text & 0x3f);
    }
    *c = value;
    return text;
}

/* Font_built_glyph_method: the glyph index of a character a strike holds,
 * else 0. Text drawing draws only such glyphs: the font's, else a fallback
 * font's. */
static int built(void *font, uint32_t c)
{
    return RV_METHOD(font, Font_built_glyph_method,
                     uint32_t (*)(void *, uint32_t))(font, c) != 0;
}

/* The font at `index` of `list`. The scaled fonts' list holds entries. The
 * fallback fonts' list holds the fonts. */
static void *font_at(void *list, uint32_t index, int scaled)
{
    void *item = NULL;
    if (!RV_METHOD(list, Array_get_method,
                   int (*)(void *, int, void *))(list, (int)index, &item) ||
        !item)
        return NULL;
    return scaled ? RV_FIELD(item, ScaledFontEntry_font, void *) : item;
}

/* Whether any font has c built. FontCache_GetOpenFonts holds the fallback
 * fonts text drawing has opened: CJK16 and CJK11. Each joins on its first
 * fallback lookup. */
static int built_anywhere(uint32_t c)
{
    void *lists[2] = {(void *)FontCache_Instance[2], FontCache_GetOpenFonts()};
    for (int l = 0; l < 2; l++)
        for (uint32_t i = 0; lists[l] && i < RV_FIELD(lists[l], Array_count, uint32_t);
             i++) {
            void *font = font_at(lists[l], i, l == 0);
            if (font && built(font, c))
                return 1;
        }
    return 0;
}

enum { MISSING_MAX = 32 };

static uint32_t collect_missing(const char *text, uint32_t *missing, uint32_t count)
{
    while (*text && count < MISSING_MAX) {
        uint32_t c;
        text = next_char(text, &c);
        if (c > 0xffff || built_anywhere(c))
            continue;
        uint32_t m = 0;
        while (m < count && missing[m] != c)
            m++;
        if (m == count)
            missing[count++] = c;
    }
    return count;
}

/* Collect once across all strings before appending strikes to the scaled
 * fonts and their fallbacks. */
void build_runtime_glyphs(void)
{
    void *list = (void *)FontCache_Instance[2];
    void *service = UI_GetResourceService();
    if (!list || !service)
        return;

    uint32_t missing[MISSING_MAX];
    uint32_t count = 0;
    for (uint32_t i = 0; i < sizeof runtime_strings / sizeof runtime_strings[0]; i++) {
        const char *text = ResourceService_GetString(service, runtime_strings[i]);
        if (text)
            count = collect_missing(text, missing, count);
    }
    if (!count)
        return;
    for (uint32_t i = 0; i < RV_FIELD(list, Array_count, uint32_t); i++) {
        void *font = font_at(list, i, 1);
        if (!font ||
            !RV_METHOD(font, Font_uses_glyph_set_method, int (*)(void *))(font) ||
            !RV_METHOD(font, Font_open_method, int (*)(void *))(font))
            continue;
        void *set = RV_METHOD(font, Font_glyph_set_method, void *(*)(void *))(font);
        if (!set)
            continue;
        for (uint32_t m = 0; m < count; m++)
            BitSet_Set(set, missing[m], 1);
        uint32_t ignored = 0;
        RV_METHOD(font, Font_build_glyphs_method,
                  int (*)(void *, uint32_t, uint32_t *))(font, GlyphStrikeKind_Append,
                                                         &ignored);
    }
    FontCache_BuildAllGlyphs(GlyphStrikeKind_Append);
}
