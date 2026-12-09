/* SPDX-License-Identifier: GPL-3.0-only */

#include "metadata_draw.c"
#include <assert.h>

static _Alignas(struct glyph) uint8_t invalid_face[8 + MAX_GLYPHS * sizeof(struct glyph)];

void *(rv_asset_load)(rv_extension_handle self, const char *name, uint32_t *bytes)
{
    return NULL;
}

void (rv_free)(rv_extension_handle self, void *block)
{
    assert(0);
}

int main(void)
{
    invalid_face[0] = MAX_GLYPHS;
    memset(invalid_face + 4, 0xff, 4);
    for (unsigned i = 0; i < MAX_GLYPHS; ++i)
        invalid_face[8 + i * sizeof(struct glyph)] = i;

    const uint8_t *cursor = invalid_face;
    uint32_t remaining = sizeof(invalid_face), pixel_count;
    const struct glyph *face;
    const uint8_t *pixels;
    unsigned count;
    assert(!decode_face(&cursor, &remaining, &face, &count, &pixels, &pixel_count));
}
