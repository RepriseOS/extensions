/* SPDX-License-Identifier: GPL-3.0-only */

#include "hebrew_visual.h"
#include <assert.h>
#include <string.h>

static void check_order(const char *logical, const char *expected)
{
    char visual[768];
    assert(strcmp(hebrew_visual_order(logical, visual, sizeof(visual)), expected) == 0);
}

int main(void)
{
    check_order("שלום עולם", "םלוע םולש");
    check_order("שלום (Live 12)", "(Live 12) םולש");
    check_order("Live 12 (שלום)", "Live 12 (םולש)");
    check_order("שָׁלוֹם", "םוֹלשָׁ");
    check_order("שלום\r\nתמר לוי", "םולש\r\nיול רמת");
    check_order("夜の散歩", "夜の散歩");
    check_order("Blue Circuit", "Blue Circuit");
    assert(metadata_starts_rtl("שלום (Live 12)", 64));
    assert(metadata_starts_rtl("02 — שלום", 64));
    assert(!metadata_starts_rtl("Live 12 — שלום", 64));
    assert(!metadata_starts_rtl("日本語 — שלום", 64));
    assert(!metadata_starts_rtl("123 —", 64));
    assert(!metadata_starts_rtl("\u2067שלום\u2069 English", 64));
    const char *with_mark = "שָלום";
    assert(strcmp(metadata_skip_cluster(with_mark, strlen(with_mark)), "לום") == 0);
    const char *last_mark = "אָשָ";
    assert(strcmp(last_mark + metadata_last_cluster(last_mark, strlen(last_mark)), "שָ") == 0);

    char visual[768];
    const char *hebrew = "שלום עולם";
    assert(hebrew_visual_order(hebrew, visual, 4) == hebrew);

    return 0;
}
