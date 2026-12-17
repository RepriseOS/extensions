/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

enum {
    EMOJI_COLOUR,
    EMOJI_MONO,
    EMOJI_OFF,
    EMOJI_FLAT,
    EMOJI_LIMIT = 32,
    FIELD_BYTES = 768
};

struct label_cache;

struct emoji_line {
    unsigned count;

    struct {
        unsigned offset;
        const struct tile *tile;
    } marks[EMOJI_LIMIT];

    char *text;
};

int emoji_enabled(void);
void emoji_prefetch(const char *text);
void emoji_mode(rv_extension_handle owner, int mode);
int emoji_prepare(struct emoji_line *line, const char *text, char *visual,
                  struct label_cache *labels);
void emoji_paint(struct emoji_line *line, void *graphics, const int32_t *bounds,
                 int align, const int32_t *source, int cache_width, int rtl);
