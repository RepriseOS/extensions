/* SPDX-License-Identifier: GPL-3.0-only */

#include "glyph_pack.c"
#include <assert.h>

enum { COUNT = 87 };

static _Alignas(struct glyph) uint8_t face_bytes[8 + COUNT * sizeof(struct glyph)];

void *(rv_asset_load)(rv_extension_handle self, const char *name, uint32_t *bytes)
{
    return NULL;
}

void(rv_free)(rv_extension_handle self, void *block)
{
    assert(0);
}

static int decodes(unsigned max)
{
    const uint8_t *cursor = face_bytes;
    uint32_t remaining = sizeof(face_bytes);
    struct face face;
    return decode_face(&cursor, &remaining, max, &face) && face.count == COUNT;
}

int main(void)
{
    /* COUNT empty glyphs in codepoint order. */
    face_bytes[0] = COUNT;
    for (unsigned i = 0; i < COUNT; ++i)
        face_bytes[8 + i * sizeof(struct glyph)] = i;
    assert(decodes(COUNT));
    /* More glyphs than the script has characters. */
    assert(!decodes(COUNT - 1));
    /* Samples past the face's sample count, 0. */
    face_bytes[8 + 4] = 0xff;
    face_bytes[8 + 5] = 0xff;
    assert(!decodes(COUNT));

    assert(!glyph_pack_load(NULL, 0) && !glyph_pack_loaded(0));
    assert(!glyph_pack_lookup(0, 0x05d0, 0));
    return 0;
}
