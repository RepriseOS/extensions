/* SPDX-License-Identifier: GPL-3.0-only */

/* What the bidi module offers main: the functions of bidi.h. The module holds
 * SheenBidi and is loaded once right-to-left text shows. */

#pragma once

#include <stddef.h>

enum { BIDI_MODULE = 1 };

struct bidi_service {
    const char *(*visual)(const char *text, char *output, size_t capacity);
    int (*starts_rtl)(const char *text, size_t capacity);
    const char *(*skip_cluster)(const char *text, size_t length);
};

/* main's side, in bidi_link.c. Until the module is loaded, bidi_visual returns
 * its text, bidi_starts_rtl returns 0 and bidi_wanted is 1 after either met
 * right-to-left text. */
int bidi_wanted(void);
int bidi_loaded(void);
void bidi_link(const struct bidi_service *service);
