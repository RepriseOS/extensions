/* SPDX-License-Identifier: GPL-3.0-only */

#include "outlines.h"
#include "script_table.h"

#include "rv_libc.h"

enum { HEADER_BYTES = 10, COMPOSITE = 0xff };

static struct script_outlines {
    uint8_t *data;
    const uint8_t *characters; /* {u16 codepoint, u16 glyph} */
    const uint8_t *offsets;    /* glyph count + 1 */
    const uint8_t *glyphs;
    unsigned units_per_em, glyph_count, character_count;
} loaded[SCRIPT_COUNT];

static unsigned read_u16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

int32_t outlines_mul_fix(int32_t a, int32_t b)
{
    int negative = (a < 0) != (b < 0);
    uint64_t ua = a < 0 ? -(int64_t)a : a, ub = b < 0 ? -(int64_t)b : b;
    int32_t c = (int32_t)((ua * ub + 0x8000) >> 16);
    return negative ? -c : c;
}

int32_t outlines_div_fix(int32_t a, int32_t b)
{
    int negative = (a < 0) != (b < 0);
    uint32_t ua = a < 0 ? -a : a, ub = b < 0 ? -b : b;
    /* Pixel sizes stay below 1 << 15 in 26.6, so the shift fits 32 bits. */
    if (!ub || ua >= 1u << 15)
        return 0x7fffffff;
    int32_t q = (int32_t)(((ua << 16) + (ub >> 1)) / ub);
    return negative ? -q : q;
}

static int decode(struct script_outlines *o, uint32_t bytes)
{
    const uint8_t *data = o->data;
    if (bytes < HEADER_BYTES || memcmp(data, "SOL1", 4))
        return 0;
    o->units_per_em = read_u16(data + 4);
    o->glyph_count = read_u16(data + 6);
    o->character_count = read_u16(data + 8);
    uint32_t tables =
        HEADER_BYTES + o->character_count * 4u + (o->glyph_count + 1u) * 2u;
    if (o->units_per_em < 16 || o->units_per_em > 16384 || !o->glyph_count ||
        tables > bytes)
        return 0;
    o->characters = data + HEADER_BYTES;
    o->offsets = o->characters + o->character_count * 4u;
    o->glyphs = data + tables;
    for (unsigned i = 0; i < o->character_count; ++i)
        if (read_u16(o->characters + i * 4 + 2) >= o->glyph_count ||
            (i &&
             read_u16(o->characters + i * 4) <= read_u16(o->characters + i * 4 - 4)))
            return 0;
    for (unsigned i = 0; i < o->glyph_count; ++i)
        if (read_u16(o->offsets + i * 2) > read_u16(o->offsets + i * 2 + 2))
            return 0;
    return read_u16(o->offsets + o->glyph_count * 2) <= bytes - tables;
}

int outlines_keep(rv_extension_handle self, int script, uint8_t *data, uint32_t bytes)
{
    struct script_outlines *o = &loaded[script];
    struct script_outlines candidate = {.data = data};
    if (!decode(&candidate, bytes)) {
        rv_free(self, data);
        return 0;
    }
    /* The preloader can run on another task. Publish data last. */
    candidate.data = NULL;
    *o = candidate;
    __asm__ volatile("" ::: "memory");
    o->data = data;
    return 1;
}

int outlines_load(rv_extension_handle self, int script)
{
    if (outlines_loaded(script))
        return 1;
    uint32_t bytes = 0;
    uint8_t *data = rv_asset_load(self, scripts[script].asset, &bytes);
    return data && outlines_keep(self, script, data, bytes);
}

int outlines_loaded(int script)
{
    return loaded[script].data != NULL;
}

unsigned outlines_units_per_em(int script)
{
    return loaded[script].units_per_em;
}

int outlines_glyph(int script, uint32_t codepoint)
{
    const struct script_outlines *o = &loaded[script];
    if (!o->data)
        return -1;
    unsigned low = 0, high = o->character_count;
    while (low < high) {
        unsigned mid = low + (high - low) / 2;
        unsigned at = read_u16(o->characters + mid * 4);
        if (codepoint == at)
            return (int)read_u16(o->characters + mid * 4 + 2);
        if (codepoint < at)
            high = mid;
        else
            low = mid + 1;
    }
    return -1;
}

struct cursor {
    const uint8_t *at, *end;
};

static int read_byte(struct cursor *c, unsigned *value)
{
    if (c->at >= c->end)
        return 0;
    *value = *c->at++;
    return 1;
}

/* A zigzag number of one byte, or of two when the first has its top bit. */
static int read_number(struct cursor *c, int32_t *value)
{
    unsigned first, second = 0;
    if (!read_byte(c, &first) || (first & 0x80 && !read_byte(c, &second)))
        return 0;
    unsigned zigzag = first & 0x80 ? (first & 0x7f) << 8 | second : first;
    *value = zigzag & 1 ? -(int32_t)(zigzag >> 1) - 1 : (int32_t)(zigzag >> 1);
    return 1;
}

static int glyph_cursor(const struct script_outlines *o, int glyph, struct cursor *c,
                        unsigned *advance)
{
    if (glyph < 0 || (unsigned)glyph >= o->glyph_count)
        return 0;
    c->at = o->glyphs + read_u16(o->offsets + glyph * 2);
    c->end = o->glyphs + read_u16(o->offsets + glyph * 2 + 2);
    unsigned low, high;
    if (!read_byte(c, &low) || !read_byte(c, &high))
        return 0;
    *advance = low | high << 8;
    return 1;
}

/* Appends a simple glyph's points, scaled and moved by dx, dy (26.6). */
static int append_simple(struct cursor *c, unsigned contours, int32_t x_scale,
                         int32_t y_scale, int32_t dx, int32_t dy, struct outline *out)
{
    unsigned first = out->point_count, points = 0;
    if (out->contour_count + contours > OUTLINE_MAX_CONTOURS)
        return 0;
    for (unsigned i = 0; i < contours; ++i) {
        unsigned last;
        if (!read_byte(c, &last) || last < points || last + first >= OUTLINE_MAX_POINTS)
            return 0;
        points = last + 1;
        out->contours[out->contour_count++] = (int16_t)(first + last);
    }
    const uint8_t *on = c->at;
    if ((uint32_t)(c->end - c->at) < (points + 7) / 8)
        return 0;
    c->at += (points + 7) / 8;
    int32_t x = 0, y = 0;
    for (unsigned i = 0; i < points; ++i) {
        int32_t step_x, step_y;
        if (!read_number(c, &step_x) || !read_number(c, &step_y))
            return 0;
        x += step_x;
        y += step_y;
        out->points[first + i] = (struct outline_point){
            outlines_mul_fix(x, x_scale) + dx, outlines_mul_fix(y, y_scale) + dy};
        /* Bound differences before squaring and normalizing for bold. */
        struct outline_point p = out->points[first + i];
        if (p.x < -8192 || p.x > 8192 || p.y < -8192 || p.y > 8192)
            return 0;
        out->tags[first + i] = on[i / 8] >> (i % 8) & 1;
    }
    out->point_count = (int16_t)(first + points);
    return 1;
}

static int32_t pixel_round(int32_t value)
{
    return (value + 32) & ~63;
}

int outlines_scale(int script, int glyph, int32_t x_scale, int32_t y_scale,
                   struct outline *out)
{
    const struct script_outlines *o = &loaded[script];
    struct cursor c;
    unsigned advance, contours;
    out->contour_count = out->point_count = 0;
    if (!o->data || !glyph_cursor(o, glyph, &c, &advance) || !read_byte(&c, &contours))
        return 0;
    out->advance = outlines_mul_fix((int32_t)advance, x_scale);
    if (out->advance < 0 || out->advance > 8192)
        return 0;
    if (contours != COMPOSITE)
        return append_simple(&c, contours, x_scale, y_scale, 0, 0, out);

    /* A component's offset is scaled and rounded to whole pixels, as
     * TrueType's ROUND_XY_TO_GRID asks. Components are simple glyphs. */
    unsigned count;
    if (!read_byte(&c, &count))
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned component, unused, component_contours;
        int32_t dx, dy;
        struct cursor part;
        if (!read_byte(&c, &component) || !read_number(&c, &dx) ||
            !read_number(&c, &dy) || !glyph_cursor(o, (int)component, &part, &unused) ||
            !read_byte(&part, &component_contours) || component_contours == COMPOSITE ||
            !append_simple(&part, component_contours, x_scale, y_scale,
                           pixel_round(outlines_mul_fix(dx, x_scale)),
                           pixel_round(outlines_mul_fix(dy, y_scale)), out))
            return 0;
    }
    return 1;
}
