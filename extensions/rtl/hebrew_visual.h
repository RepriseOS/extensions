/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef REPRISE_HEBREW_VISUAL_H
#define REPRISE_HEBREW_VISUAL_H

#include <stddef.h>

/* Length of a complete metadata string containing Hebrew letters, else zero. */
size_t hebrew_metadata_length(const char *text, size_t capacity);

/* Returns text unchanged by returning its original pointer when a visual
 * copy is unnecessary or does not fit. The output buffer is caller-owned. */
const char *hebrew_visual_order(const char *text, char *output, size_t capacity);

/* Determines the line direction from the original tag before visual reordering. */
int metadata_starts_rtl(const char *text, size_t capacity);

/* Skips a visible character and its trailing marks in an already visual string. */
const char *metadata_skip_cluster(const char *text, size_t length);

/* Finds the start of the last character and its trailing marks. */
size_t metadata_last_cluster(const char *text, size_t length);

#endif
