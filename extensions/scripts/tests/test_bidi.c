/* SPDX-License-Identifier: GPL-3.0-only */

#include "bidi.h"
#include "labels.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

void *bidi_allocate(size_t bytes)
{
    return malloc(bytes);
}

void bidi_free(void *block)
{
    free(block);
}

static void check_order(const char *logical, const char *expected)
{
    char visual[768];
    assert(strcmp(bidi_visual(logical, visual, sizeof(visual)), expected) == 0);
}

static void check_labels(void)
{
    struct label_cache cache = {0};
    char text[256] = "שלום (Live 12)";
    char out[768];
    const char *english = "Morning Light";
    assert(label_visual(&cache, english, out, sizeof out) == english);
    assert(cache.next == 0);
    assert(label_visual(&cache, text, out, sizeof out) == out);
    assert(!strcmp(out, "(Live 12) םולש"));
    memcpy(out, "…", 3);
    assert(label_visual(&cache, text, out, sizeof out) == out);
    assert(!strcmp(out, "(Live 12) םולש") && cache.next == 1);
    assert(label_visual(&cache, text, out, 4) == text);

    /* The caller may reuse the same buffer for the next song. */
    strcpy(text, "שָׁלוֹם");
    assert(!strcmp(label_visual(&cache, text, out, sizeof out), "םוֹלשָׁ"));
    assert(!strcmp(label_visual(NULL, text, out, sizeof out), "םוֹלשָׁ"));
    label_visual(&cache, "תמר", out, sizeof out);
    label_visual(&cache, "לוי", out, sizeof out);
    assert(!strcmp(cache.entries[0].input, "לוי"));

    memset(text, 'x', sizeof text);
    memcpy(text, "א", 2);
    text[LABEL_BYTES] = 0;
    assert(label_visual(&cache, text, out, sizeof out) == out && cache.next == 1);
    text[LABEL_BYTES - 1] = 0;
    assert(label_visual(&cache, text, out, sizeof out) == out && cache.next == 2);
}

int main(void)
{
    check_labels();
    check_order("שלום עולם", "םלוע םולש");
    check_order("שלום (Live 12)", "(Live 12) םולש");
    check_order("Live 12 (שלום)", "Live 12 (םולש)");
    check_order("שָׁלוֹם", "םוֹלשָׁ");
    check_order("שלום\r\nתמר לוי", "םולש\r\nיול רמת");
    check_order("夜の散歩", "夜の散歩");
    check_order("Blue Circuit", "Blue Circuit");
    /* Arabic is outside the script table: Apple's order stays. */
    check_order("مرحبا", "مرحبا");
    assert(bidi_starts_rtl("שלום (Live 12)", 64));
    assert(bidi_starts_rtl("02 — שלום", 64));
    assert(!bidi_starts_rtl("Live 12 — שלום", 64));
    assert(!bidi_starts_rtl("日本語 — שלום", 64));
    assert(!bidi_starts_rtl("123 —", 64));
    assert(!bidi_starts_rtl("⁧שלום⁩ English", 64));
    const char *with_mark = "שָלום";
    assert(strcmp(bidi_skip_cluster(with_mark, strlen(with_mark)), "לום") == 0);
    const char *latin_mark = "éx";
    assert(strcmp(bidi_skip_cluster(latin_mark, strlen(latin_mark)), "x") == 0);

    assert(bidi_rtl_length("שלום", 64) == strlen("שלום"));
    assert(!bidi_rtl_length("Blue", 64));
    assert(!bidi_rtl_length("שלום", 4));
    /* A sequence cut by the capacity is no character. */
    assert(!bidi_rtl_length("a\xd7", 2));

    char visual[768];
    const char *hebrew = "שלום עולם";
    assert(bidi_visual(hebrew, visual, 4) == hebrew);

    return 0;
}
