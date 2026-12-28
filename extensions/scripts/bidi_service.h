/* SPDX-License-Identifier: GPL-3.0-only */

/* What the bidi module offers main: the functions of bidi.h and
 * those of outlines.h it calls. The module holds SheenBidi, the outlines and
 * the filters on Apple's fonts, and is loaded once text in a script shows. */

#pragma once

#include "outlines.h"

#include <stddef.h>

enum { BIDI_MODULE = 1 };

struct bidi_service {
    const char *(*visual)(const char *text, char *output, size_t capacity);
    int (*starts_rtl)(const char *text, size_t capacity);
    const char *(*skip_cluster)(const char *text, size_t length);
    int (*outlines_load)(rv_extension_handle self, int script);
    int (*outlines_keep)(rv_extension_handle self, int script, uint8_t *data,
                         uint32_t bytes);
    int (*outlines_loaded)(int script);
    int (*outlines_glyph)(int script, uint32_t codepoint);
};

/* main's side, in bidi_link.c. Until the module is loaded, bidi_visual returns
 * its text, bidi_starts_rtl returns 0 and bidi_wanted is 1 after either met
 * right-to-left text, and no outlines are loaded. */
int bidi_wanted(void);
int bidi_loaded(void);
void bidi_link(const struct bidi_service *service);
