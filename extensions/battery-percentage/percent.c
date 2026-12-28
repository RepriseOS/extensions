/* SPDX-License-Identifier: GPL-3.0-only */

#include "percent.h"
#include "osos-2.0.5.h"
#include <stddef.h>

enum {
    SAMPLE_X = 270,
    SAMPLE_Y = 10,
    LOW_BATTERY_PCT = 8,
};

/* Calibrated iPod Classic (6G/7G) 0..100% curves in 10% steps (millivolts),
 * matching Rockbox's firmware/target/arm/s5l8702/ipod6g/powermgmt-6g.c. */
static const uint16_t discharge_mv[11] = {
    3500, 3670, 3720, 3750, 3770, 3800, 3860, 3920, 3980, 4070, 4170,
};

static const uint16_t charge_mv[11] = {
    3700, 3820, 3900, 3950, 3990, 4030, 4070, 4120, 4170, 4190, 4200,
};

static uint16_t u16_le(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint32_t u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static int luminance_rgb(unsigned r, unsigned g, unsigned b)
{
    return (int)((54u * r + 183u * g + 19u * b) >> 8);
}

static int luminance_argb(uint32_t c)
{
    return luminance_rgb((c >> 16) & 255u, (c >> 8) & 255u, c & 255u);
}

static int abs_diff(int a, int b)
{
    return a >= b ? a - b : b - a;
}

void battery_estimator_init(struct battery_estimator *est)
{
    est->mv_q8 = 0;
    est->samples = 0;
    est->busy_skips = 0;
    est->since_step = 0;
    est->mode = BATTERY_MODE_DISCHARGING;
    est->initialized = 0;
    est->displayed = -1;
}

int32_t battery_adc_to_mv_q8(uint32_t raw)
{
    if (raw > BATTERY_ADC_MAX)
        return -1;
    uint32_t scaled = (raw * (2000u * 256u) + 511u) / BATTERY_ADC_MAX;
    return (int32_t)(scaled + (2250u << 8));
}

int battery_voltage_q8_to_percent_x10(int32_t mv_q8, uint8_t mode)
{
    if (mode == BATTERY_MODE_FULL)
        return 1000;
    const uint16_t *table =
        mode == BATTERY_MODE_CHARGING ? charge_mv : discharge_mv;
    int max_x10 = mode == BATTERY_MODE_CHARGING ? 990 : 1000;

    if (mv_q8 <= ((int32_t)table[0] << 8))
        return 0;
    if (mv_q8 >= ((int32_t)table[10] << 8))
        return max_x10;

    int i = 0;
    while (i < 9 && ((int32_t)table[i + 1] << 8) <= mv_q8)
        i++;

    int32_t lo = (int32_t)table[i] << 8;
    int32_t hi = (int32_t)table[i + 1] << 8;
    uint32_t span = (uint32_t)(hi - lo);
    uint32_t frac = ((uint32_t)(mv_q8 - lo) * 100 + span / 2) / span;
    int pct_x10 = i * 100 + (int)frac;
    return pct_x10 > max_x10 ? max_x10 : pct_x10;
}

int battery_estimator_step(struct battery_estimator *est, uint32_t raw_adc,
                           int adc_ok, uint8_t mode, int high_load)
{
    int mode_changed = est->initialized && mode != est->mode;
    if (mode_changed) {
        /* Re-seed EMA and re-enter the settling window when plugging,
         * unplugging or completing charge so the new curve does not inherit
         * stale loaded/charging voltage. */
        est->samples = 0;
        est->busy_skips = 0;
        est->since_step = 0;
        est->mode = mode;
    }

    if (mode == BATTERY_MODE_FULL) {
        est->mode = BATTERY_MODE_FULL;
        est->displayed = 100;
        est->since_step = 0;
        if (adc_ok) {
            int32_t mv_q8 = battery_adc_to_mv_q8(raw_adc);
            if (mv_q8 >= 0) {
                est->mv_q8 = mv_q8;
                est->initialized = 1;
                est->samples = 1;
            }
        }
        return 100;
    }

    if (!adc_ok)
        return est->displayed;
    int32_t mv_q8 = battery_adc_to_mv_q8(raw_adc);
    if (mv_q8 < 0)
        return est->displayed;

    /* Defer saggy high-load readings while discharging unless battery is low
     * or we have deferred too many consecutive polls. */
    if (high_load && est->initialized && est->samples > 0 &&
        mode == BATTERY_MODE_DISCHARGING && est->displayed >= LOW_BATTERY_PCT &&
        est->busy_skips < BATTERY_MAX_BUSY_SKIPS) {
        est->busy_skips++;
        return est->displayed;
    }
    est->busy_skips = 0;

    if (!est->initialized || est->samples == 0) {
        est->mv_q8 = mv_q8;
        est->samples = 1;
        est->mode = mode;
        est->initialized = 1;
    } else {
        uint32_t n =
            est->samples < BATTERY_EMA_WINDOW ? est->samples + 1u : BATTERY_EMA_WINDOW;
        int32_t diff = mv_q8 - est->mv_q8;
        uint32_t change = ((uint32_t)(diff >= 0 ? diff : -diff) + n / 2) / n;
        est->mv_q8 += diff >= 0 ? (int32_t)change : -(int32_t)change;
        if (est->samples < 0xffffffffu)
            est->samples++;
    }

    int target_x10 = battery_voltage_q8_to_percent_x10(est->mv_q8, mode);
    int target_pct = (int)((unsigned)(target_x10 + 5) / 10);
    if (mode == BATTERY_MODE_CHARGING && target_pct > 99)
        target_pct = 99;

    if (est->displayed < 0 || mode_changed) {
        est->displayed = (int8_t)target_pct;
        est->since_step = 0;
        return est->displayed;
    }

    if (mode == BATTERY_MODE_CHARGING && est->displayed > 99)
        est->displayed = 99;

    if (est->since_step < 0xffffffffu)
        est->since_step++;

    int cur = est->displayed;
    int cur_x10 = cur * 10;

    if (est->samples <= BATTERY_SETTLE_SAMPLES) {
        /* Cold-boot or post-plug settling window: track smoothly in both
         * directions with light hysteresis so a saggy first sample recovers. */
        if (target_x10 == 0 && cur > 0) {
            cur = 0;
        } else if (mode == BATTERY_MODE_DISCHARGING && target_x10 >= 1000 && cur < 100) {
            cur = 100;
        } else if (mode == BATTERY_MODE_CHARGING && target_x10 >= 990 && cur < 99) {
            cur = 99;
        } else if (target_x10 <= cur_x10 - BATTERY_SETTLE_HYST_X10 ||
                   target_x10 >= cur_x10 + BATTERY_SETTLE_HYST_X10) {
            cur = target_pct;
        }
        if (cur != est->displayed) {
            est->displayed = (int8_t)cur;
            est->since_step = 0;
        }
        return est->displayed;
    }

    if (mode == BATTERY_MODE_DISCHARGING) {
        int want_down = (target_x10 <= cur_x10 - BATTERY_HYSTERESIS_X10) ||
                        (target_x10 == 0 && cur > 0);
        if (want_down && cur > 0) {
            if (est->since_step >= BATTERY_STEP_MIN_SAMPLES ||
                cur_x10 - target_x10 >= BATTERY_FAST_DROP_X10) {
                est->displayed = (int8_t)(cur - 1);
                est->since_step = 0;
            }
        } else if (target_x10 >= cur_x10 + BATTERY_RECOVERY_DEADBAND_X10 && cur < 100) {
            if (est->since_step >= BATTERY_STEP_MIN_SAMPLES) {
                est->displayed = (int8_t)(cur + 1);
                est->since_step = 0;
            }
        }
    } else {
        int want_up = (target_x10 >= cur_x10 + BATTERY_HYSTERESIS_X10) ||
                      (target_x10 >= 990 && cur < 99);
        if (want_up && cur < 99) {
            if (est->since_step >= BATTERY_STEP_MIN_SAMPLES ||
                target_x10 - cur_x10 >= BATTERY_FAST_DROP_X10) {
                est->displayed = (int8_t)(cur + 1);
                est->since_step = 0;
            }
        } else if (target_x10 <= cur_x10 - BATTERY_RECOVERY_DEADBAND_X10 && cur > 0) {
            if (est->since_step >= BATTERY_STEP_MIN_SAMPLES) {
                est->displayed = (int8_t)(cur - 1);
                est->since_step = 0;
            }
        }
    }

    return est->displayed;
}

int battery_percent_from_gauge(int plug_visible, uint32_t cached_level, int low_override,
                               uint32_t fallback_fraction)
{
    uint32_t level;
    if (low_override) {
        level = BATTERY_LOW_OVERRIDE_LEVEL;
    } else if (plug_visible) {
        return 100;
    } else if (cached_level <= BATTERY_GAUGE_MAX) {
        level = cached_level;
    } else if (fallback_fraction <= BATTERY_FRACTION_MAX) {
        level = (fallback_fraction * BATTERY_GAUGE_MAX) >> 8;
    } else {
        return -1;
    }
    if (level > BATTERY_GAUGE_MAX)
        level = BATTERY_GAUGE_MAX;
    return (int)((level * 100u + BATTERY_GAUGE_MAX / 2u) / BATTERY_GAUGE_MAX);
}

void battery_percent_format(int percent, int show_symbol, char out[8])
{
    unsigned pos = 0;
    if (percent < 0 || percent > 100) {
        out[0] = '\0';
        return;
    }
    if (percent >= 100) {
        out[pos++] = '1';
        out[pos++] = '0';
        out[pos++] = '0';
    } else if (percent >= 10) {
        out[pos++] = (char)('0' + (unsigned)percent / 10);
        out[pos++] = (char)('0' + (unsigned)percent % 10);
    } else {
        out[pos++] = (char)('0' + percent);
    }
    if (show_symbol)
        out[pos++] = '%';
    out[pos] = '\0';
}

int battery_glyph_mask(const uint8_t *bgra, uint8_t *mask, int width, int height,
                       const uint8_t *edges, unsigned count, int *top)
{
    if (!count)
        return 0;

    int first = height, last = -1;
    for (unsigned i = 0; i < count; i++) {
        if (edges[i + 1] > width)
            return 0;

        int has_ink = 0;
        for (int y = 0; y < height; y++) {
            for (int x = edges[i]; x < edges[i + 1]; x++) {
                int pos = y * width + x;
                mask[pos] = 255 - bgra[pos * 4 + 2];
                if (mask[pos] < 32)
                    continue;
                has_ink = 1;
                if (y < first)
                    first = y;
                if (y > last)
                    last = y;
            }
        }
        if (!has_ink)
            return 0;
    }
    *top = first;
    return last - first + 1;
}

int battery_percent_engraved(uint32_t view_id, uint32_t background)
{
    return view_id == RES_StatusBarWhite_Battery && luminance_argb(background) >= 128;
}

int battery_percent_baseline(int view_h, int ink_h, int cap_above)
{
    if (ink_h <= 0 || cap_above <= 0)
        return view_h > 2 ? view_h - 2 : view_h;
    return (view_h - ink_h) / 2 + cap_above;
}

int battery_percent_intersect_rect(int32_t dst[4], const int32_t clip[4])
{
    if (clip[0] > dst[0])
        dst[0] = clip[0];
    if (clip[1] > dst[1])
        dst[1] = clip[1];
    if (clip[2] < dst[2])
        dst[2] = clip[2];
    if (clip[3] < dst[3])
        dst[3] = clip[3];
    return dst[0] < dst[2] && dst[1] < dst[3];
}

static int sample_bmap_luminance(const uint8_t *bmap)
{
    if (!bmap)
        return -1;
    uint16_t raw_fmt = u16_le(bmap + BMap_format);
    uint16_t fmt = (uint16_t)(raw_fmt & ~BMapFormat_ByteSwapped);
    uint16_t stride = u16_le(bmap + BMap_stride);
    int32_t top = (int32_t)u32_le(bmap + BMap_bounds + Rect_top);
    int32_t left = (int32_t)u32_le(bmap + BMap_bounds + Rect_left);
    int32_t h = (int32_t)u32_le(bmap + BMap_bounds + Rect_bottom) - top;
    int32_t w = (int32_t)u32_le(bmap + BMap_bounds + Rect_right) - left;
    if (w <= 0 || h <= 0 || !stride)
        return -1;
    int32_t x = SAMPLE_X < w ? SAMPLE_X : w - 1;
    int32_t y = SAMPLE_Y < h ? SAMPLE_Y : h / 2;
    const uint8_t *payload = bmap + BMap_payload;
    enum { palette_offset = BMap_palette - BMap_payload };
    _Static_assert(BMap_colors == BMap_payload, "indexed bitmap color count");

    if (fmt == BMapFormat_Indexed8) {
        uint32_t colors = u32_le(payload);
        if (!colors || colors > 256u)
            return -1;
        uint8_t idx = payload[palette_offset + colors * 4u + (uint32_t)y * stride + (uint32_t)x];
        if (idx >= colors)
            return -1;
        const uint8_t *bgra = payload + palette_offset + (uint32_t)idx * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    if (fmt == BMapFormat_Indexed16) {
        uint32_t colors = u32_le(payload);
        if (!colors || colors > 65536u)
            return -1;
        const uint8_t *p =
            payload + palette_offset + colors * 4u + (uint32_t)y * stride + (uint32_t)x * 2u;
        uint16_t idx = u16_le(p);
        if (raw_fmt & BMapFormat_ByteSwapped)
            idx = (uint16_t)((idx >> 8) | (idx << 8));
        if (idx >= colors)
            return -1;
        const uint8_t *bgra = payload + palette_offset + (uint32_t)idx * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    if (fmt == BMapFormat_RGB565) {
        uint16_t px = u16_le(payload + (uint32_t)y * stride + (uint32_t)x * 2u);
        if (raw_fmt & BMapFormat_ByteSwapped)
            px = (uint16_t)((px >> 8) | (px << 8));
        unsigned r = ((px >> 11) & 31u) * 255u / 31u;
        unsigned g = ((px >> 5) & 63u) * 255u / 63u;
        unsigned b = (px & 31u) * 255u / 31u;
        return luminance_rgb(r, g, b);
    }
    if (fmt == BMapFormat_BGRA8888) {
        const uint8_t *bgra = payload + (uint32_t)y * stride + (uint32_t)x * 4u;
        return luminance_rgb(bgra[2], bgra[1], bgra[0]);
    }
    return -1;
}

uint32_t battery_percent_dark_bar_color(const uint8_t *bmap, uint32_t text_color,
                                        uint32_t bg_color)
{
    int bar_lum = sample_bmap_luminance(bmap);
    if (bar_lum < 0 || bar_lum < 128)
        return BATTERY_DARK_BAR_STOCK_TEXT;
    int text_lum = luminance_argb(text_color);
    int bg_lum = luminance_argb(bg_color);
    return abs_diff(text_lum, bar_lum) >= abs_diff(bg_lum, bar_lum) ? text_color
                                                                    : bg_color;
}
