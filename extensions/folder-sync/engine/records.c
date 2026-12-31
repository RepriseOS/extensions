// SPDX-License-Identifier: GPL-3.0-only
#include "records.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

const unsigned char *record_view(struct cursor *c, uint32_t pos, uint32_t n, uint32_t limit)
{
    if (pos > limit || n > limit - pos || n > c->room) {
        return NULL;
    }
    if (pos < c->base || pos - c->base > c->available || n > c->available - (pos - c->base)) {
        uint32_t count = c->file.size - pos;
        if (count > c->room) {
            count = c->room;
        }
        c->available = 0;
        if (c->file.read(c->file.handle, pos, c->block, count)) {
            c->error = IO_ERROR;
            return NULL;
        }
        c->base = pos;
        c->available = count;
    }
    return c->block + (pos - c->base);
}

const unsigned char *record_open(struct cursor *c, uint32_t at, uint32_t limit, const char *tag,
                                 uint32_t minimum, struct record *out)
{
    const unsigned char *p = record_view(c, at, minimum, limit);
    if (!p || memcmp(p, tag, 4)) {
        return NULL;
    }
    uint32_t header = word(p + 4), total = word(p + 8);
    if (header < minimum || header > total || total > limit - at) {
        return NULL;
    }
    *out = (struct record){at + header, at + total, word(p + 12)};
    return p;
}

/* Adler-32 over the byte stream. Limit the second accumulator before overflow. */
uint32_t record_sum(uint32_t sum, const unsigned char *p, uint32_t bytes)
{
    uint32_t a = sum & 65535, b = sum >> 16;
    while (bytes) {
        uint32_t n = bytes > 5552 ? 5552 : bytes;
        bytes -= n;
        while (n--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return a | (b << 16);
}
