/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* One value in a translated text, without rv_format and the division it
 * brings into a module. */

#include <stdint.h>

/* Copies `text` with `value` in place of its conversion (%s, %d, %1$s) into
 * `out`, cut at a whole character when it does not fit. */
static inline void fill_text(char *out, uint32_t capacity, const char *text,
                             const char *value)
{
    uint32_t n = 0;
    const char *rest = 0;
    while (*text || rest) {
        if (!*text) {
            text = rest;
            rest = 0;
            continue;
        }
        if (*text == '%' && value) {
            do
                text++;
            while (*text && (*text < 'a' || *text > 'z'));
            rest = *text ? text + 1 : text;
            text = value;
            value = 0;
            continue;
        }
        if (n == capacity - 1) {
            while (n && (*text & 0xc0) == 0x80)
                text = &out[--n];
            break;
        }
        out[n++] = *text++;
    }
    out[n] = 0;
}
