/* SPDX-License-Identifier: GPL-3.0-only */

#include "glyph_pack.h"
#include "script_table.h"

#include <stddef.h>
#include "rv_libc.h"

_Static_assert(sizeof(struct glyph) == 10, "glyph asset layout changed");
_Static_assert(offsetof(struct glyph, pixels) == 8, "glyph asset alignment changed");

struct face {
    const struct glyph *glyphs;
    unsigned count;
    const uint8_t *pixels; /* two 4-bit samples a byte, the first in the low half */
    uint32_t pixel_count;
};

static struct pack {
    uint8_t *data;
    struct face face[2]; /* regular, bold */
} packs[SCRIPT_COUNT];

static uint16_t read_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int decode_face(const uint8_t **cursor, uint32_t *remaining, unsigned max,
                       struct face *face)
{
    if (*remaining < 8)
        return 0;
    uint16_t n = read_u16(*cursor);
    uint32_t pixel_len = read_u32(*cursor + 4);
    uint32_t packed_len = pixel_len / 2u + pixel_len % 2u;
    *cursor += 8;
    *remaining -= 8;
    if (!n || n > max || (uint32_t)n * sizeof(struct glyph) > *remaining ||
        packed_len > *remaining - (uint32_t)n * sizeof(struct glyph) ||
        ((uintptr_t)*cursor % _Alignof(struct glyph)) != 0)
        return 0;
    const struct glyph *records = (const struct glyph *)*cursor;
    for (unsigned i = 0; i < n; ++i) {
        const struct glyph *g = &records[i];
        if ((uint32_t)g->pixels + (uint32_t)g->width * g->height > pixel_len ||
            (i && records[i - 1].codepoint >= g->codepoint))
            return 0;
    }
    *cursor += (uint32_t)n * sizeof(struct glyph);
    *face = (struct face){records, n, *cursor, pixel_len};
    *cursor += packed_len;
    *remaining -= (uint32_t)n * sizeof(struct glyph) + packed_len;
    return 1;
}

static int decode(const uint8_t *data, uint32_t bytes, unsigned max,
                  struct face face[2])
{
    if (bytes < 4 || memcmp(data, "SGP1", 4))
        return 0;
    const uint8_t *cursor = data + 4;
    uint32_t remaining = bytes - 4;
    if (!decode_face(&cursor, &remaining, max, &face[0]))
        return 0;
    if (remaining && (uintptr_t)cursor % _Alignof(struct glyph)) {
        if (*cursor++ != 0)
            return 0;
        --remaining;
    }
    return decode_face(&cursor, &remaining, max, &face[1]) && !remaining;
}

int glyph_pack_load(rv_extension_handle self, int script)
{
    struct pack *pack = &packs[script];
    if (pack->data)
        return 1;
    uint32_t bytes = 0;
    uint8_t *data = rv_asset_load(self, scripts[script].asset, &bytes);
    if (!data)
        return 0;
    struct face face[2];
    if (!decode(data, bytes, scripts[script].last - scripts[script].first + 1u, face)) {
        rv_free(self, data);
        return 0;
    }
    pack->face[0] = face[0];
    pack->face[1] = face[1];
    pack->data = data;
    return 1;
}

int glyph_pack_loaded(int script)
{
    return packs[script].data != NULL;
}

const struct glyph *glyph_pack_lookup(int script, uint32_t codepoint, int bold)
{
    if (!packs[script].data)
        return NULL;
    const struct face *face = &packs[script].face[bold ? 1 : 0];
    unsigned low = 0, high = face->count;
    while (low < high) {
        unsigned mid = low + (high - low) / 2;
        if (codepoint == face->glyphs[mid].codepoint)
            return &face->glyphs[mid];
        if (codepoint < face->glyphs[mid].codepoint)
            high = mid;
        else
            low = mid + 1;
    }
    return NULL;
}

int glyph_pack_unpack(int script, const struct glyph *glyph, int bold, uint8_t *out,
                      unsigned capacity)
{
    if (!packs[script].data || !glyph || !out)
        return 0;
    const struct face *face = &packs[script].face[bold ? 1 : 0];
    uintptr_t address = (uintptr_t)glyph;
    uintptr_t start = (uintptr_t)face->glyphs;
    uintptr_t end = start + (uintptr_t)face->count * sizeof(*face->glyphs);
    unsigned samples = (unsigned)glyph->width * glyph->height;
    if (address < start || address >= end || samples > capacity ||
        (uint32_t)glyph->pixels + samples > face->pixel_count)
        return 0;
    for (unsigned i = 0; i < samples; ++i) {
        unsigned at = (unsigned)glyph->pixels + i;
        out[i] = (uint8_t)((face->pixels[at >> 1] >> ((at & 1) * 4)) & 0x0f);
    }
    return 1;
}
