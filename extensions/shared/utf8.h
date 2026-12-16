/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef REPRISE_SHARED_UTF8_H
#define REPRISE_SHARED_UTF8_H

#include <stddef.h>
#include <stdint.h>

/* Native strings and FAT names may encode a UTF-16 pair as two CESU-8
 * triples. Consume one scalar from a nonempty input, replacing bad units. */
static inline unsigned utf8_next(const uint8_t *s, size_t n, uint32_t *cp)
{
    uint8_t c = s[0], lo = 0x80, hi = 0xbf;
    uint32_t v;
    unsigned need, i;
    if (c < 0x80) { *cp = c; return 1; }
    if (c >= 0xc2 && c <= 0xdf)      { need = 1; v = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { need = 2; v = c & 0x0f; if (c == 0xe0) lo = 0xa0; }
    else if (c >= 0xf0 && c <= 0xf4) { need = 3; v = c & 0x07; if (c == 0xf0) lo = 0x90; if (c == 0xf4) hi = 0x8f; }
    else { *cp = 0xfffd; return 1; }
    for (i = 1; i <= need; i++) {
        if (i >= n || s[i] < lo || s[i] > hi) { *cp = 0xfffd; return i; }
        lo = 0x80; hi = 0xbf;
        v = v << 6 | (s[i] & 0x3f);
    }
    if (v >= 0xd800 && v <= 0xdfff) {
        if (v < 0xdc00 && n >= 6 && s[3] == 0xed && (s[4] & 0xf0) == 0xb0 &&
            (s[5] & 0xc0) == 0x80) {
            *cp = 0x10000 + ((v - 0xd800) << 10) + ((s[4] & 15) << 6) + (s[5] & 63);
            return 6;
        }
        v = 0xfffd;
    }
    *cp = v;
    return need + 1;
}

static inline unsigned utf8_encode(uint8_t *dst, uint32_t cp)
{
    if ((cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) cp = 0xfffd;
    if (cp < 0x80u) {
        dst[0] = (uint8_t)cp;
        return 1;
    } else if (cp < 0x800u) {
        dst[0] = (uint8_t)(0xc0u | (cp >> 6));
        dst[1] = (uint8_t)(0x80u | (cp & 0x3fu));
        return 2;
    } else if (cp < 0x10000u) {
        dst[0] = (uint8_t)(0xe0u | (cp >> 12));
        dst[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        dst[2] = (uint8_t)(0x80u | (cp & 0x3fu));
        return 3;
    } else {
        dst[0] = (uint8_t)(0xf0u | (cp >> 18));
        dst[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3fu));
        dst[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        dst[3] = (uint8_t)(0x80u | (cp & 0x3fu));
        return 4;
    }
}

static inline size_t utf8_clean(char *dst, size_t cap, const char *src, size_t len)
{
    size_t used = 0;
    while (len && used + 1 < cap) {
        uint32_t cp;
        unsigned n = utf8_next((const uint8_t *)src, len, &cp);
        uint8_t bytes[4];
        unsigned count = utf8_encode(bytes, cp);
        if (used + count >= cap) break;
        for (unsigned i = 0; i < count; i++) dst[used++] = (char)bytes[i];
        src += n;
        len -= n;
    }
    if (cap) dst[used] = 0;
    return used;
}

#endif
