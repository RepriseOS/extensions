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

static uint32_t mv_to_raw(int mv)
{
    if (mv <= 2250)
        return 0;
    uint32_t raw = (uint32_t)(((mv - 2250) * 1023 + 1000) / 2000);
    return raw > BATTERY_ADC_MAX ? BATTERY_ADC_MAX : raw;
}

static void test_adc_and_curves(void)
{
    assert(battery_adc_to_mv_q8(0) == (2250 << 8));
    assert(battery_adc_to_mv_q8(1023) == (4250 << 8));
    assert(battery_adc_to_mv_q8(1024) == -1);
    /* Emulator default raw 844 -> ~3900 mV. */
    int32_t q8_844 = battery_adc_to_mv_q8(844);
    assert(q8_844 >= (3899 << 8) && q8_844 <= (3901 << 8));

    /* Discharge curve knots and interpolation. */
    assert(battery_voltage_q8_to_percent_x10(3400 << 8, BATTERY_MODE_DISCHARGING) == 0);
    assert(battery_voltage_q8_to_percent_x10(3500 << 8, BATTERY_MODE_DISCHARGING) == 0);
    assert(battery_voltage_q8_to_percent_x10(3670 << 8, BATTERY_MODE_DISCHARGING) == 100);
    assert(battery_voltage_q8_to_percent_x10(3760 << 8, BATTERY_MODE_DISCHARGING) == 350);
    assert(battery_voltage_q8_to_percent_x10(3900 << 8, BATTERY_MODE_DISCHARGING) == 667);
    assert(battery_voltage_q8_to_percent_x10(4170 << 8, BATTERY_MODE_DISCHARGING) == 1000);
    assert(battery_voltage_q8_to_percent_x10(4250 << 8, BATTERY_MODE_DISCHARGING) == 1000);

    /* Charge curve knots and 99% clamp while actively charging. */
    assert(battery_voltage_q8_to_percent_x10(3700 << 8, BATTERY_MODE_CHARGING) == 0);
    assert(battery_voltage_q8_to_percent_x10(3900 << 8, BATTERY_MODE_CHARGING) == 200);
    assert(battery_voltage_q8_to_percent_x10(4095 << 8, BATTERY_MODE_CHARGING) == 650);
    assert(battery_voltage_q8_to_percent_x10(4190 << 8, BATTERY_MODE_CHARGING) == 900);
    assert(battery_voltage_q8_to_percent_x10(4200 << 8, BATTERY_MODE_CHARGING) == 990);
    assert(battery_voltage_q8_to_percent_x10(4250 << 8, BATTERY_MODE_CHARGING) == 990);

    /* Full mode always reports 100.0%. */
    assert(battery_voltage_q8_to_percent_x10(3900 << 8, BATTERY_MODE_FULL) == 1000);
}

static void test_estimator_boot_and_settling(void)
{
    struct battery_estimator est;
    battery_estimator_init(&est);

    /* Failed ADC before init yields -1. */
    assert(battery_estimator_step(&est, 0, 0, BATTERY_MODE_DISCHARGING, 0) == -1);
    assert(battery_estimator_step(&est, 2000, 1, BATTERY_MODE_DISCHARGING, 0) == -1);

    /* Saggy first boot read (~3850 mV -> 58%) recovers smoothly to ~67% (3900 mV)
     * during the cold-boot settling window. */
    int p0 = battery_estimator_step(&est, mv_to_raw(3850), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p0 >= 57 && p0 <= 59);
    int p = p0;
    for (int i = 0; i < 20; i++)
        p = battery_estimator_step(&est, mv_to_raw(3900), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p >= 65 && p <= 67);
}

static void test_estimator_steady_monotonic_and_hysteresis(void)
{
    struct battery_estimator est;
    battery_estimator_init(&est);

    /* Settle at 3760 mV (35%, flattest region of the Li-ion curve). */
    int p = -1;
    for (int i = 0; i < BATTERY_SETTLE_SAMPLES + 5; i++)
        p = battery_estimator_step(&est, mv_to_raw(3760), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 35);

    /* Brief 10 s backlight sag (-12 mV -> 5 ticks) is absorbed by EMA + hysteresis. */
    for (int i = 0; i < 5; i++)
        p = battery_estimator_step(&est, mv_to_raw(3748), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 35);

    /* Moderate upward voltage bounce (+10 mV -> ~40%) must NOT tick up while discharging. */
    for (int i = 0; i < 40; i++)
        p = battery_estimator_step(&est, mv_to_raw(3770), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 35);

    /* Re-settle at 3760 mV, then sustain a real slow discharge to 3740 mV (~27%). */
    for (int i = 0; i < 60; i++)
        p = battery_estimator_step(&est, mv_to_raw(3760), 1, BATTERY_MODE_DISCHARGING, 0);
    int prev = p;
    for (int i = 0; i < 120; i++) {
        p = battery_estimator_step(&est, mv_to_raw(3740), 1, BATTERY_MODE_DISCHARGING, 0);
        assert(p <= prev);
        assert(prev - p <= 1);
        prev = p;
    }
    assert(p >= 26 && p <= 28);

    /* Extreme sustained rebound after heavy load (>= 12% above displayed) recovers slowly. */
    for (int i = 0; i < 120; i++)
        p = battery_estimator_step(&est, mv_to_raw(3900), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p > 35);
}

static void test_estimator_minute_samples(void)
{
    struct battery_estimator est;
    battery_estimator_init(&est);
    int p = -1;
    for (int i = 0; i < BATTERY_SETTLE_SAMPLES; i++)
        p = battery_estimator_step(&est, mv_to_raw(3800), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 50);

    /* One minute with a dip of 20 mV, as while the disk runs. */
    p = battery_estimator_step(&est, mv_to_raw(3780), 1, BATTERY_MODE_DISCHARGING, 1);
    assert(p == 50);

    /* An hour from 3800 to 3770 mV (40%): the display falls with it. */
    for (int i = 0; i < 60; i++) {
        int next = battery_estimator_step(&est, mv_to_raw(3800 - i / 2), 1,
                                          BATTERY_MODE_DISCHARGING, 1);
        assert(next <= p && next >= p - 2);
        assert(next <= 50 - i / 6 + 4);
        p = next;
    }
    assert(p >= 40 && p <= 42);

    /* The 2 s samples after a wake continue the average: a dip of 20 s moves it by 2. */
    int before = p;
    for (int i = 0; i < 10; i++)
        p = battery_estimator_step(&est, mv_to_raw(3750), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p <= before && p >= before - 2);

    /* A sleep took the battery to 3720 mV (20%): the display is there in 10 minutes. */
    for (int i = 0; i < BATTERY_SETTLE_SAMPLES; i++)
        p = battery_estimator_step(&est, mv_to_raw(3720), 1, BATTERY_MODE_DISCHARGING, 0);
    for (int i = 0; i < 10; i++)
        p = battery_estimator_step(&est, mv_to_raw(3720), 1, BATTERY_MODE_DISCHARGING, 1);
    assert(p >= 20 && p <= 23);

    /* Charging from 40% to 90% in an hour: the display keeps up. */
    p = battery_estimator_step(&est, mv_to_raw(4000), 1, BATTERY_MODE_CHARGING, 0);
    for (int i = 0; i < BATTERY_SETTLE_SAMPLES; i++)
        p = battery_estimator_step(&est, mv_to_raw(4000), 1, BATTERY_MODE_CHARGING, 0);
    for (int i = 0; i < 60; i++) {
        int mv = 3990 + i * 200 / 60;
        int next = battery_estimator_step(&est, mv_to_raw(mv), 1, BATTERY_MODE_CHARGING, 1);
        assert(next >= p);
        p = next;
        int real = battery_voltage_q8_to_percent_x10((int32_t)mv << 8, BATTERY_MODE_CHARGING) / 10;
        assert(p <= real + 3 && p >= real - 6);
    }
    assert(p >= 80);
}

static void test_estimator_charging_and_transitions(void)
{
    struct battery_estimator est;
    battery_estimator_init(&est);

    /* Start discharging at 3900 mV (67%). */
    int p = battery_estimator_step(&est, mv_to_raw(3900), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 67);

    /* Plug in charger: voltage rises to 4095 mV -> ~65% on charging curve immediately. */
    p = battery_estimator_step(&est, mv_to_raw(4095), 1, BATTERY_MODE_CHARGING, 0);
    assert(p >= 64 && p <= 66);

    /* Charge up to 4250 mV: stays clamped at 99% while actively charging. */
    for (int i = 0; i < 80; i++)
        p = battery_estimator_step(&est, mv_to_raw(4250), 1, BATTERY_MODE_CHARGING, 0);
    assert(p == 99);

    /* Small dip while charging in steady state must NOT tick down. */
    for (int i = 0; i < 20; i++)
        p = battery_estimator_step(&est, mv_to_raw(4190), 1, BATTERY_MODE_CHARGING, 0);
    assert(p == 99);

    /* Charge completion (plug icon / FULL) reports 100% immediately. */
    p = battery_estimator_step(&est, mv_to_raw(4200), 1, BATTERY_MODE_FULL, 0);
    assert(p == 100);

    /* Unplugging resets onto the discharge curve immediately. */
    p = battery_estimator_step(&est, mv_to_raw(4160), 1, BATTERY_MODE_DISCHARGING, 0);
    assert(p == 99);
}

static void test_gauge_mapping(void)
{
    assert(battery_percent_from_gauge(0, 22, 0, 0) == 100);
    assert(battery_percent_from_gauge(0, 16, 0, 0) == 73);
    assert(battery_percent_from_gauge(0, 11, 0, 0) == 50);
    assert(battery_percent_from_gauge(0, 1, 0, 0) == 5);
    assert(battery_percent_from_gauge(0, 0, 0, 0) == 0);

    /* Plug icon (fully charged on external power) always reports 100%. */
    assert(battery_percent_from_gauge(1, 16, 0, 0) == 100);
    assert(battery_percent_from_gauge(1, 23, 0, 257) == 100);

    /* Low-battery override matches Apple's level 5 (23%). */
    assert(battery_percent_from_gauge(0, 22, 1, 256) == 23);
    assert(battery_percent_from_gauge(1, 22, 1, 256) == 23);

    /* Uninitialized cache (0x17) falls back to Battery_GetChargeFraction. */
    assert(battery_percent_from_gauge(0, 0x17, 0, 256) == 100);
    assert(battery_percent_from_gauge(0, 0x17, 0, 187) == 73);
    assert(battery_percent_from_gauge(0, 0x17, 0, 0) == 0);
    assert(battery_percent_from_gauge(0, 0x17, 0, 257) == -1);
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
    test_adc_and_curves();
    test_estimator_boot_and_settling();
    test_estimator_steady_monotonic_and_hysteresis();
    test_estimator_minute_samples();
    test_estimator_charging_and_transitions();
    test_gauge_mapping();
    test_format();
    test_glyph_mask();
    test_baseline_and_clip();
    test_engraving();
    test_dark_bar_color();
    return 0;
}
