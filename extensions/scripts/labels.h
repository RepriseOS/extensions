/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#include "bidi.h"
#include "rv_libc.h"

/* The title, artist and album can be redrawn together. Keep only short,
 * successfully reordered strings. Width, style and clipping stay per draw. */
enum { LABEL_COUNT = 3, LABEL_BYTES = 128 };

struct label_cache {
    struct label {
        char input[LABEL_BYTES];
        char output[LABEL_BYTES];
        unsigned bytes;
    } entries[LABEL_COUNT];
    unsigned next;
};

static inline const char *label_visual(struct label_cache *cache, const char *text,
                                       char *output, size_t capacity)
{
    if (!cache || !text || capacity < LABEL_BYTES)
        return bidi_visual(text, output, capacity);

    for (unsigned i = 0; i < LABEL_COUNT; ++i) {
        const struct label *entry = &cache->entries[i];
        if (entry->bytes && text[0] == entry->input[0] && !strcmp(text, entry->input)) {
            /* fit_right may insert an ellipsis into the caller's copy. */
            memcpy(output, entry->output, entry->bytes);
            return output;
        }
    }
    const char *result = bidi_visual(text, output, capacity);
    if (result == output) {
        size_t in = strlen(text) + 1;
        size_t out = strlen(output) + 1;
        if (in <= LABEL_BYTES && out <= LABEL_BYTES) {
            struct label *entry = &cache->entries[cache->next];
            memcpy(entry->input, text, in);
            memcpy(entry->output, output, out);
            entry->bytes = out;
            cache->next = (cache->next + 1) % LABEL_COUNT;
        }
    }
    return result;
}
