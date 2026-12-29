/* SPDX-License-Identifier: GPL-3.0-only */

#include "../percent.c"
#include <assert.h>
#include <string.h>

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void test_format(void)
{
    char buf[8];
    for (int symbol = 0; symbol <= 1; symbol++) {
        battery_percent_format(100, symbol, buf);
        assert(strcmp(buf, symbol ? "100%" : "100") == 0);
        battery_percent_format(73, symbol, buf);
        assert(strcmp(buf, symbol ? "73%" : "73") == 0);
        battery_percent_format(5, symbol, buf);
        assert(strcmp(buf, symbol ? "5%" : "5") == 0);
        battery_percent_format(0, symbol, buf);
        assert(strcmp(buf, symbol ? "0%" : "0") == 0);
        battery_percent_format(-1, symbol, buf);
        assert(strcmp(buf, "") == 0);
        battery_percent_format(101, symbol, buf);
        assert(strcmp(buf, "") == 0);
    }
}

static void test_glyph_mask(void)
{
    uint8_t pixels[4 * 3 * 4], mask[4 * 3];
    const uint8_t edges[] = {0, 2, 4};
    int top;
    memset(pixels, 255, sizeof pixels);

    /* A partial preload must not leave the second glyph blank for all of sync. */
    pixels[4 * 4 + 2] = 0;
    assert(!battery_glyph_mask(pixels, mask, 4, 3, edges, 2, &top));
    pixels[11 * 4 + 2] = 127;
    assert(battery_glyph_mask(pixels, mask, 4, 3, edges, 2, &top) == 2);
    assert(top == 1);
    assert(mask[0] == 0 && mask[4] == 255 && mask[11] == 128);

    assert(!battery_glyph_mask(pixels, mask, 4, 3, edges, 0, &top));
    assert(!battery_glyph_mask(pixels, mask, 3, 3, edges, 2, &top));
}

static void test_baseline_and_clip(void)
{
    /* 13 px view with 9 px ink sitting 9 px above baseline -> top=2, baseline=11. */
    assert(battery_percent_baseline(13, 9, 9) == 11);
    /* Fallback when metrics unavailable. */
    assert(battery_percent_baseline(13, 0, 0) == 11);

    int32_t r[4] = {3, 260, 16, 315};
    int32_t c[4] = {0, 270, 20, 300};
    assert(battery_percent_intersect_rect(r, c) == 1);
    assert(r[0] == 3 && r[1] == 270 && r[2] == 16 && r[3] == 300);

    int32_t disjoint[4] = {0, 0, 20, 100};
    assert(battery_percent_intersect_rect(r, disjoint) == 0);
}

static void test_engraving(void)
{
    assert(battery_percent_engraved(RES_StatusBarWhite_Battery, 0xffffffffu));
    assert(battery_percent_engraved(RES_StatusBarWhite_Battery, 0xff808080u));
    assert(!battery_percent_engraved(RES_StatusBarWhite_Battery, 0xff7f7f7fu));
    assert(!battery_percent_engraved(RES_NowPlaying_Battery_ImageView, 0xffffffffu));
}

static void test_dark_bar_color(void)
{
    /* Null bitmap defaults to stock light grey. */
    assert(battery_percent_dark_bar_color(NULL, 0xff000000u, 0xffffffffu) ==
           BATTERY_DARK_BAR_STOCK_TEXT);

    /* Indexed8 dark bar -> stock light grey. */
    uint8_t bmap[0x1c + 4 + 8 + 16];
    memset(bmap, 0, sizeof bmap);
    put16(bmap + 0, 0x64); /* Indexed8 */
    put16(bmap + 4, 4);    /* stride */
    bmap[6] = 8;
    put32(bmap + 0x10, 4); /* bottom */
    put32(bmap + 0x14, 4); /* right */
    put32(bmap + 0x1c, 2); /* 2 palette entries */
    /* entry 0: dark (20, 20, 20), entry 1: light (240, 240, 240) */
    bmap[0x20 + 0] = 20;
    bmap[0x20 + 1] = 20;
    bmap[0x20 + 2] = 20;
    bmap[0x20 + 3] = 255;
    bmap[0x20 + 4] = 240;
    bmap[0x20 + 5] = 240;
    bmap[0x20 + 6] = 240;
    bmap[0x20 + 7] = 255;
    memset(bmap + 0x28, 0, 16);
    assert(battery_percent_dark_bar_color(bmap, 0xff111111u, 0xfff8f8f8u) ==
           BATTERY_DARK_BAR_STOCK_TEXT);

    /* Light custom bar picks darker contrasting role (text_color). */
    memset(bmap + 0x28, 1, 16);
    assert(battery_percent_dark_bar_color(bmap, 0xff111111u, 0xfff8f8f8u) ==
           0xff111111u);
    /* If background is darker than text, picks background for higher contrast. */
    assert(battery_percent_dark_bar_color(bmap, 0xffeeeeeeu, 0xff181818u) ==
           0xff181818u);
}

int main(void)
{
    test_format();
    test_glyph_mask();
    test_baseline_and_clip();
    test_engraving();
    test_dark_bar_color();
    return 0;
}
