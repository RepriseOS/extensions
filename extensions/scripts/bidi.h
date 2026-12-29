/* SPDX-License-Identifier: GPL-3.0-only */

/* Right-to-left text in the order Apple draws it, left to right. */

#pragma once

#include <stddef.h>

/* The length of `text` when it ends within `capacity` and holds a character
 * of a right-to-left script of the table or the right-to-left mark, else 0. */
size_t bidi_rtl_length(const char *text, size_t capacity);

/* `text` in visual order in `output`, mirrored brackets included. Returns
 * `text` itself when it needs no reordering or the result overflows
 * `capacity`. */
const char *bidi_visual(const char *text, char *output, size_t capacity);

/* Whether the first strong character outside isolates is right to left. */
int bidi_starts_rtl(const char *text, size_t capacity);

/* Skips a visible character and its combining marks in a visual string. */
const char *bidi_skip_cluster(const char *text, size_t length);
