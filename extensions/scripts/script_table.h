/* SPDX-License-Identifier: GPL-3.0-only */

/* The scripts Scripts draws. Each has an outlines asset, read when text in
 * the script first shows, and a range of glyph indices past those of Apple's
 * scalable fonts, one for each codepoint. */

#pragma once

#include <stdint.h>

struct script {
    char code[4];         /* ISO 15924 */
    uint16_t first, last; /* the codepoints */
    uint16_t index;       /* the glyph index of `first` */
    uint8_t rtl;          /* written right to left */
    const char *asset;
};

/* SCRIPT_MAX_SPAN holds every script's codepoint range, a multiple of 8. */
enum { SCRIPT_COUNT = 1, SCRIPT_MAX_SPAN = 0x70 };

extern const struct script scripts[SCRIPT_COUNT];

/* The script of `codepoint`, or -1. */
int script_of(uint32_t codepoint);
/* The script whose code is the string `code`, or -1. */
int script_named(const char *code);
