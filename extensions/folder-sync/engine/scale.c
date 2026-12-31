// SPDX-License-Identifier: GPL-3.0-only
#include "picture.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

/* A line keeps four bits below the point: enough for 16384 rows in a sum. */
enum { LINE_BITS = 4 };

uint32_t scale_bytes(uint32_t width)
{
    return width * 3 * (4 + 2 + 1) + 4;
}

void scale_begin(struct scale *s, void *memory, uint32_t from_width, uint32_t from_height, uint32_t width,
                 uint32_t height, int fill)
{
    s->from_width = from_width;
    s->from_height = from_height;
    s->to_width = s->width = width;
    s->to_height = s->height = height;
    if (!fill && from_width * height > from_height * width) {
        s->to_height = (width * from_height + from_width / 2) / from_width;
        s->to_height += !s->to_height;
    } else if (!fill) {
        s->to_width = (height * from_width + from_height / 2) / from_height;
        s->to_width += !s->to_width;
    }
    s->left = (width - s->to_width) / 2;
    s->top = (height - s->to_height) / 2;
    s->left_over = from_height;
    s->done = 0;
    s->inverse = ((1u << 31) / from_width) >> 3;
    s->sums = memory;
    s->line = (unsigned char *)(s->sums + width * 3);
    s->out = s->line + width * 6;
    memset(memory, 0, scale_bytes(width));
}

/* One row in the new width. */
static void squeeze(struct scale *s, const unsigned char *p)
{
    uint16_t *out = (uint16_t *)s->line;
    uint32_t each = s->to_width, whole = s->from_width, room = whole, half = 1u << 23;
    uint32_t r = 0, g = 0, b = 0, inverse = s->inverse;
    for (uint32_t x = 0; x < whole; x++, p += 3) {
        uint32_t part = each;
        while (part >= room) {
            r += p[0] * room;
            g += p[1] * room;
            b += p[2] * room;
            out[0] = (uint16_t)(((uint64_t)r * inverse + half) >> 24);
            out[1] = (uint16_t)(((uint64_t)g * inverse + half) >> 24);
            out[2] = (uint16_t)(((uint64_t)b * inverse + half) >> 24);
            out += 3;
            r = g = b = 0;
            part -= room;
            room = whole;
        }
        r += p[0] * part;
        g += p[1] * part;
        b += p[2] * part;
        room -= part;
    }
}

static void give(struct scale *s)
{
    unsigned char *out = s->out + s->left * 3;
    uint32_t inverse = (1u << 31) / s->from_height;
    for (uint32_t i = 0; i < s->to_width * 3; i++) {
        uint32_t v =
            (uint32_t)(((uint64_t)s->sums[i] * inverse + (1ull << (30 + LINE_BITS))) >> (31 + LINE_BITS));
        out[i] = (unsigned char)(v > 255 ? 255 : v);
        s->sums[i] = 0;
    }
    s->row(s->handle, s->top + s->done++, s->out);
}

void scale_row(struct scale *s, const unsigned char *rgb)
{
    if (s->from_width == s->to_width && s->from_height == s->to_height) {
        memcpy(s->out + s->left * 3, rgb, s->to_width * 3);
        s->row(s->handle, s->top + s->done++, s->out);
        return;
    }
    const uint16_t *line = (const uint16_t *)s->line;
    uint32_t part = s->to_height, n = s->to_width * 3;
    squeeze(s, rgb);
    while (part >= s->left_over) {
        for (uint32_t i = 0; i < n; i++) {
            s->sums[i] += line[i] * s->left_over;
        }
        part -= s->left_over;
        s->left_over = s->from_height;
        give(s);
    }
    for (uint32_t i = 0; part && i < n; i++) {
        s->sums[i] += line[i] * part;
    }
    s->left_over -= part;
}
