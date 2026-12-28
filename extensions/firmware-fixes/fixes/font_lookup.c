/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple looks a scaled font up by comparing its family name with that of every
 * font made so far, and only then its size and style. Views do this on every
 * draw. This compares the numbers first and the name last. */

#include "osos-2.0.5.h"
#include "../fix.h"

enum { STYLE_ANY = 0x80, STYLE_FLAG = 4 };

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* Apple keeps the last match, so this starts at the end. Without one Apple's
 * code goes on to make the font. */
static void on_find(uint32_t *font, const char *family, int size, uint32_t style,
                    const void *next)
{
    void *list = (void *)FontCache_Instance[FontCache_scaled_fonts / 4];
    if (list) {
        uint8_t *const *entries = RV_FIELD(list, Array_storage, uint8_t *const *);
        for (int i = RV_FIELD(list, Array_count, int); i-- > 0;) {
            const uint8_t *entry = entries[i];
            uint32_t entry_style = entry[ScaledFontEntry_style];
            if (RV_FIELD(entry, ScaledFontEntry_size, const int16_t) != size ||
                (style != STYLE_ANY && entry_style != style) ||
                !same((const char *)entry + ScaledFontEntry_family, family))
                continue;
            font[0] = RV_FIELD(entry, ScaledFontEntry_font, const uint32_t) |
                      ((style & STYLE_FLAG) != 0);
            font[1] = 0;
            return;
        }
    }
    rv_hook_next(next, (uint32_t)font, (uint32_t)family, (uint32_t)size, style, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_FontCache_Resolve_FindScaled_call, on_find),
};

const struct fix font_lookup = FIX(hooks);
