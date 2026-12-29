/* SPDX-License-Identifier: GPL-3.0-only */

/* Right-to-left text in a view that wraps it. Apple breaks the stored text
 * into lines; each line is then drawn in visual order. */

#pragma once

#include <stdint.h>

/* From wrapped_begin to wrapped_end, lines drawn in `graphics` are lines of
 * `text`. */
void wrapped_begin(void *graphics, const char *text);
void wrapped_end(void);

/* Text_DrawLine and GraphicsContext_DrawUtf8Truncated. */
int wrapped_line(void *context, const char *text, int count, int width,
                 const void *next, uint32_t align, uint32_t unused, void *layout);
int wrapped_shortened(void *context, const char *text, const char *ellipsis, int width,
                      const void *next, uint32_t align, uint32_t mode);
