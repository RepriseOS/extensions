/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BATTERY_PERCENTAGE_PERCENT_H
#define BATTERY_PERCENTAGE_PERCENT_H

#include <stdint.h>

enum {
    BATTERY_GAUGE_MAX = 22,
    BATTERY_FRACTION_MAX = 256,
    BATTERY_LOW_OVERRIDE_LEVEL = 5,
    BATTERY_ADC_MAX = 1023,
    BATTERY_EMA_WINDOW = 30,          /* ~60 s time constant at 2 s polling */
    BATTERY_SETTLE_SAMPLES = 30,      /* Allow two-way settling for first ~60 s */
    BATTERY_MINUTE_WINDOW = 5,        /* Samples a minute apart, on battery */
    BATTERY_MINUTE_WINDOW_CHARGING = 2,
    BATTERY_HYSTERESIS_X10 = 15,      /* 1.5% deadband before stepping */
    BATTERY_SETTLE_HYST_X10 = 12,     /* 1.2% deadband while settling */
    BATTERY_RECOVERY_DEADBAND_X10 = 120, /* 12% opposite-direction override */
    BATTERY_STEP_MIN_SAMPLES = 7,     /* ~14 s minimum between steady-state 1% steps */
    BATTERY_FAST_DROP_X10 = 100,      /* Bypass rate limit when >= 10% behind */
    BATTERY_ICON_GAP = 3,
};

#define BATTERY_DARK_BAR_STOCK_TEXT 0xffd3d3d3u

enum battery_charge_mode {
    BATTERY_MODE_DISCHARGING = 0,
    BATTERY_MODE_CHARGING = 1,
    BATTERY_MODE_FULL = 2,
};

struct battery_estimator {
    int32_t mv_q8;       /* Filtered voltage in Q8 millivolts (1/256 mV) */
    uint32_t samples;    /* Accepted samples since init or mode change */
    uint32_t since_step; /* Accepted samples since last displayed step */
    uint8_t mode;        /* Last battery_charge_mode */
    uint8_t initialized; /* 1 once mv_q8 holds a valid sample */
    int8_t displayed;    /* Displayed 0..100, or -1 before first valid read */
};

/* Initializes `est` to an empty state. */
void battery_estimator_init(struct battery_estimator *est);

/* Converts raw 10-bit PCF50635 BATSNS_SUBTR ADC (0..1023) to Q8 millivolts
 * using raw * 2000 / 1023 + 2250. Returns -1 if `raw > BATTERY_ADC_MAX`. */
int32_t battery_adc_to_mv_q8(uint32_t raw);

/* Interpolates Q8 millivolts to tenths of a percent (0..1000) using Rockbox's
 * calibrated iPod Classic discharge and charge voltage tables. Clamps to 990
 * while actively charging; returns 1000 when mode is BATTERY_MODE_FULL. */
int battery_voltage_q8_to_percent_x10(int32_t mv_q8, uint8_t mode);

/* Feeds one periodic raw ADC reading (0..1023) into `est`, updating the Q8
 * millivolt EMA and monotonic/hysteresis display filter. Returns the filtered
 * 0..100 percentage, or -1 if no valid sample has been received yet. `minute` is 1 for
 * one of the samples a minute apart. It counts for more than one of a 2 s series and
 * brings the display to within a point of the average. */
int battery_estimator_step(struct battery_estimator *est, uint32_t raw_adc,
                           int adc_ok, uint8_t mode, int minute);

/* Fallback mapping from Apple's 0..22 gauge state to 0..100 (or -1). Used only
 * if raw ADC reads have not yet succeeded. */
int battery_percent_from_gauge(int plug_visible, uint32_t cached_level, int low_override,
                               uint32_t fallback_fraction);

/* Formats 0..100 with an optional % suffix. Invalid values produce empty text. */
void battery_percent_format(int percent, int show_symbol, char out[8]);

/* Convert black-on-white BGRA to coverage. edges holds count + 1 x positions.
 * Return the ink height, or zero to retry if any glyph is missing. */
int battery_glyph_mask(const uint8_t *bgra, uint8_t *mask, int width, int height,
                       const uint8_t *edges, unsigned count, int *top);

int battery_percent_engraved(uint32_t view_id, uint32_t background);

/* Computes the baseline Y inside a `view_h`-tall box so ink of height `ink_h`
 * whose top sits `cap_above` pixels above the baseline is vertically centred. */
int battery_percent_baseline(int view_h, int ink_h, int cap_above);

/* Intersects `dst` with `clip` in place (`top, left, bottom, right`).
 * Returns 1 when the resulting rect is non-empty. */
int battery_percent_intersect_rect(int32_t dst[4], const int32_t clip[4]);

/* Picks a readable text colour for a dark status bar (`NowPlaying_StatusBar_Image`).
 * Returns stock light grey on dark bars; if a custom theme replaced the bar
 * with light artwork, picks whichever of `text_color` or `bg_color` contrasts
 * more with the artwork behind the percentage. */
uint32_t battery_percent_dark_bar_color(const uint8_t *bmap, uint32_t text_color,
                                        uint32_t bg_color);

#endif
