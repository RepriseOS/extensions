/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef EXTENSION_INFO_BROWSE_H
#define EXTENSION_INFO_BROWSE_H
#include "rv_api.h"

/* The handle of the browse module, for rv_text. */
extern rv_extension_handle self;

/* Appends `text` to `out`, NUL-terminated before `end`; returns the new end. */
char *put_text(char *out, const char *end, const char *text);
/* Appends `bytes` as "6.0 KB"; returns the new end. */
char *put_size(char *out, const char *end, uint32_t bytes);
/* Appends template `id` of translations/en.toml with its %s arguments; returns
 * the new end. */
char *put_template(char *out, const char *end, rv_text_id id, const char *a,
                   const char *b);

/* The Memory Usage page, and the extensions' "156.2 KB Used" for the Usage
 * row. */
char *usage_used(char *out, const char *end);
void usage_draw(const struct rv_context *ctx, int width, int height);
int usage_input(const struct rv_context *ctx, const struct rv_input *input);

#endif
