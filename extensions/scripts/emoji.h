/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

enum {
    EMOJI_COLOUR,
    EMOJI_FLAT,
    EMOJI_MONO,
    EMOJI_OFF,
    EMOJI_LIMIT = 32,
    EMOJI_CENTRE = -0x8000,
    FIELD_BYTES = 768,
    /* A drawn line: each emoji is up to a byte longer than in the field. */
    LINE_BYTES = FIELD_BYTES + EMOJI_LIMIT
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
/* `visual` holds LINE_BYTES. */
int emoji_prepare(struct emoji_line *line, const char *text, char *visual,
                  struct label_cache *labels);
/* A scrolling line: the copied window of the cached line, the cache width
 * and the fade side. */
struct emoji_marquee {
    const int32_t *source;
    int cache_width;
    int rtl;
};

/* Paints the line's emoji over the text Apple drew in `bounds`. The emoji
 * sit on the text at `baseline`, or in the middle of `bounds` for
 * EMOJI_CENTRE. `marquee` is NULL for a static line. */
void emoji_paint(struct emoji_line *line, void *graphics, const int32_t *bounds,
                 int align, int baseline, const struct emoji_marquee *marquee);
