/* SPDX-License-Identifier: GPL-3.0-only */

#include "labels.h"
#include "script_table.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Substitute a different RTL script for the production table. This tests
 * visual order and caching only, without fonts or contextual shaping. */
const struct script scripts[SCRIPT_COUNT] = {
    {.first = 0x0600, .last = 0x06ff, .rtl = 1},
};

int script_of(uint32_t cp)
{
    return cp >= scripts[0].first && cp <= scripts[0].last ? 0 : -1;
}

static unsigned allocations;

void *bidi_allocate(size_t bytes)
{
    ++allocations;
    return malloc(bytes);
}

void bidi_free(void *block)
{
    free(block);
}

int main(void)
{
    struct label_cache cache = {0};
    const char *text = "بَت (Live 12)";
    char out[128];
    assert(!bidi_rtl_length("שלום", sizeof out));
    assert(bidi_starts_rtl(text, sizeof out));
    assert(!bidi_starts_rtl("Live 12 — بَت", sizeof out));
    assert(label_visual(&cache, text, out, sizeof out) == out);
    assert(!strcmp(out, "(Live 12) تبَ"));
    assert(!strcmp(bidi_skip_cluster(text, strlen(text)), "ت (Live 12)"));
    allocations = 0;
    out[0] = 0;
    assert(label_visual(&cache, text, out, sizeof out) == out);
    assert(!strcmp(out, "(Live 12) تبَ") && allocations == 0);
    return 0;
}
