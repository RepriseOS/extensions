/* SPDX-License-Identifier: GPL-3.0-only */

#include "bidi.h"
#include "bidi_service.h"
#include <stdint.h>

static const struct bidi_service *linked;
static int wanted;

int bidi_wanted(void)
{
    return wanted;
}

int bidi_loaded(void)
{
    return linked != NULL;
}

void bidi_link(const struct bidi_service *service)
{
    linked = service;
}

const char *bidi_visual(const char *text, char *output, size_t capacity)
{
    if (!bidi_rtl_length(text, capacity))
        return text;
    if (linked)
        return linked->visual(text, output, capacity);
    wanted = 1;
    return text;
}

/* Whether a character of the Unicode blocks with right-to-left letters, or the
 * right-to-left mark, is in `text`. */
static int holds_rtl(const char *text, size_t capacity)
{
    const uint8_t *p = (const uint8_t *)text;
    for (size_t i = 0; i < capacity && p[i]; i++) {
        if (p[i] < 0xd6)
            continue;
        unsigned second = i + 1 < capacity ? p[i + 1] : 0;
        unsigned third = second && i + 2 < capacity ? p[i + 2] : 0;
        if (p[i] <= 0xdf /* U+0590 to U+07FF */ ||
            (p[i] == 0xe0 && second < 0xa4) /* to U+08FF */ ||
            (p[i] == 0xe2 && second == 0x80 && third == 0x8f) /* U+200F */ ||
            (p[i] == 0xef && second >= 0xac && second <= 0xbb) /* U+FB00 to U+FEFF */ ||
            (p[i] == 0xf0 && second == 0x90 && third >= 0xa0) /* U+10800 to U+10FFF */
            ||
            (p[i] == 0xf0 && second == 0x9e && third >= 0xa0) /* U+1E800 to U+1EFFF */)
            return 1;
    }
    return 0;
}

int bidi_starts_rtl(const char *text, size_t capacity)
{
    if (linked)
        return linked->starts_rtl(text, capacity);
    if (holds_rtl(text, capacity))
        wanted = 1;
    return 0;
}

/* Called for a string that bidi_starts_rtl accepted. */
const char *bidi_skip_cluster(const char *text, size_t length)
{
    return linked ? linked->skip_cluster(text, length) : text + (length != 0);
}

int outlines_load(rv_extension_handle self, int script)
{
    return linked && linked->outlines_load(self, script);
}

int outlines_keep(rv_extension_handle self, int script, uint8_t *data, uint32_t bytes)
{
    if (linked)
        return linked->outlines_keep(self, script, data, bytes);
    rv_free(self, data);
    return 0;
}

int outlines_loaded(int script)
{
    return linked && linked->outlines_loaded(script);
}

int outlines_glyph(int script, uint32_t codepoint)
{
    return linked ? linked->outlines_glyph(script, codepoint) : -1;
}
