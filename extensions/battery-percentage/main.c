/* SPDX-License-Identifier: GPL-3.0-only */

/* Battery percentage in the status bar.
 *
 * Every status bar template holds a PowerStatusView (`psts`) anchored to the
 * right edge of the bar, with PlayStatus, Lock and the screen title chained to
 * its left edge. Widening PowerStatusView to hold the percentage beside the
 * right-aligned battery bitmap automatically shifts those icons and shrinks the
 * title bounds without overlapping them.
 *
 * Rather than reusing Apple's coarse 16-bucket gauge, we sample the PCF50635
 * 10-bit battery ADC directly, smooth millivolts with a ~60 s EMA (reset on
 * charger state transitions and gated on high-load reads), interpolate over
 * calibrated iPod Classic discharge and charge curves, and apply monotonic
 * hysteresis so the 1% readout stays steady under transient load. */

#include "osos-2.0.5.h"
#include "percent.h"
#include "../shared/glyphs.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

enum {
    FONT_SIZE = 0x36, /* Helvetica bold, matched to the 13 px battery body */
    CHILD_PLUG = 27,  /* StatusBar*_Battery_Image_Plug (fully charged) */
    CHARGE_UI_CHARGING = 1,
    CHARGE_UI_FULL = 3,
    POLL_MS = 2000,
    PROBE_W = 48,
    PROBE_H = 24,
    PROBE_BASELINE = 18,
};

static rv_extension_handle self;
static struct rv_timer *poll_timer;
static int stopping;

static uint32_t font[2];
static uint8_t font_ready;
static int ink_h;
static int cap_above;

static struct battery_estimator estimator;
static int cached_percent = -2;
static char cached_text[8];
static int cached_text_w;

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* Renders "08%" once into a small scratch bitmap to find the exact pixel bounds
 * of digit ink relative to the baseline so the percentage centres vertically
 * with the 13 px battery icon. */
static void probe_ink_metrics(void)
{
    const uint32_t payload = PROBE_W * PROBE_H * 4u;
    uint8_t *scratch = rv_alloc(self, BMap_payload + payload);
    if (!scratch)
        return;
    memset(scratch, 0, BMap_payload);
    put_u16(scratch + BMap_format, BMapFormat_BGRA8888);
    put_u16(scratch + BMap_stride, PROBE_W * 4u);
    scratch[BMap_depth] = 32;
    put_u32(scratch + BMap_bounds + 8, PROBE_H);
    put_u32(scratch + BMap_bounds + 12, PROBE_W);
    put_u32(scratch + BMap_payload_bytes, payload);
    uint8_t *pixels = scratch + BMap_payload;
    memset(pixels, 0xff, payload);

    uint32_t bmp[Bitmap_bytes / 4], gc[GraphicsContext_bytes / 4];
    Bitmap_Construct(bmp);
    GraphicsContext_InitFromBitmapResource(gc, bmp, scratch);
    static const uint8_t black[4] = {0, 0, 0, 0xff};
    GraphicsContext_SetFont(gc, font);
    GraphicsContext_SetColor(gc, black);
    GraphicsContext_SetDrawMode(gc, GraphicsDrawMode_Text);
    GraphicsContext_SetTextPen(gc, 2, PROBE_BASELINE);
    GraphicsContext_DrawUtf8(gc, "08%");
    GraphicsContext_Destroy(gc);
    Bitmap_Destroy(bmp);

    int top = PROBE_H, bottom = -1;
    for (int y = 0; y < PROBE_H; y++) {
        for (int x = 0; x < PROBE_W; x++) {
            uint8_t c = (uint8_t)(0xffu - pixels[(y * PROBE_W + x) * 4 + 2]);
            if (c >= 32u) {
                if (y < top)
                    top = y;
                if (y > bottom)
                    bottom = y;
            }
        }
    }
    rv_free(self, scratch);
    if (bottom >= top) {
        ink_h = bottom - top + 1;
        cap_above = PROBE_BASELINE - top;
    }
}

static void add_digits(void *set)
{
    BitSet_AddUtf8(set, "0123456789%");
}

/* Let Apple build the glyphs. Status bar callbacks can run during preload. */
static uint32_t preload_digits(uint32_t preloader, uint32_t kind, uint32_t incremental,
                               const void *next)
{
    if (!font[0])
        Font_Construct(font, "Helvetica", FONT_SIZE, 1);
    if (font[0])
        preload_glyphs((void *)preloader, incremental, (void *)font[0], add_digits);
    return rv_hook_next(next, preloader, kind, incremental, 0, 0, 0);
}

static int ensure_font(void)
{
    if (font_ready)
        return 1;
    if (!font[0])
        return 0;
    uint32_t gc[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(gc);
    GraphicsContext_SetFont(gc, font);
    int pct_w = GraphicsContext_MeasureUtf8(gc, "%");
    GraphicsContext_Destroy(gc);
    if (pct_w <= 0)
        return 0;
    font_ready = 1;
    probe_ink_metrics();
    return 1;
}

static int measure_text(const char *text)
{
    if (!text || !text[0] || !ensure_font())
        return 0;
    uint32_t gc[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(gc);
    GraphicsContext_SetFont(gc, font);
    int w = GraphicsContext_MeasureUtf8(gc, text);
    GraphicsContext_Destroy(gc);
    return w > 0 ? w : 0;
}

static int instance_plug_visible(void *view)
{
    if (!view)
        return 0;
    int32_t count = RV_FIELD(view, View_child_count, int32_t);
    void *const *items = RV_FIELD(view, View_child_items, void *const *);
    if (count <= CHILD_PLUG || !items || !items[CHILD_PLUG])
        return 0;
    return View_IsVisible(items[CHILD_PLUG]);
}

static int any_plug_visible(void)
{
    int32_t count = RV_FIELD(PowerStatusView_Instances, PtrArray_count, int32_t);
    void *const *items =
        RV_FIELD(PowerStatusView_Instances, PtrArray_items, void *const *);
    if (!items)
        return 0;
    for (int32_t i = 0; i < count; i++) {
        if (items[i] && instance_plug_visible(items[i]))
            return 1;
    }
    return 0;
}

static uint8_t read_charge_mode(void *hint_view)
{
    int plug = hint_view ? instance_plug_visible(hint_view) : any_plug_visible();
    if (plug)
        return BATTERY_MODE_FULL;
    uint32_t state = Power_GetChargeUiState();
    if (state == CHARGE_UI_FULL)
        return BATTERY_MODE_FULL;
    if (state == CHARGE_UI_CHARGING)
        return BATTERY_MODE_CHARGING;
    return BATTERY_MODE_DISCHARGING;
}

static int read_percent(void *hint_view, int force_sample)
{
    uint8_t mode = read_charge_mode(hint_view);
    if (!force_sample && estimator.initialized && mode == estimator.mode)
        return estimator.displayed;

    uint32_t raw = 0;
    int adc_ok = (Battery_ReadRawAdc(&raw) == 0 && raw <= BATTERY_ADC_MAX);
    int high_load = Battery_IsHighLoadActive() != 0;
    int pct = battery_estimator_step(&estimator, raw, adc_ok, mode, high_load);
    if (pct >= 0)
        return pct;

    int plug = mode == BATTERY_MODE_FULL;
    uint32_t cached = RV_FIELD(BatteryGauge_State, BatteryGauge_level, uint32_t);
    int low = BatteryGauge_LowOverride != 0;
    uint32_t fallback =
        (!low && !plug && cached > BATTERY_GAUGE_MAX) ? Battery_GetChargeFraction() : 0;
    return battery_percent_from_gauge(plug, cached, low, fallback);
}

/* Updates cached_text and cached_text_w. Returns 1 when either changed. */
static int update_cached_percent(void *hint_view, int force_sample)
{
    int pct = read_percent(hint_view, force_sample);
    if (pct == cached_percent && (pct < 0 || cached_text_w > 0))
        return 0;
    int prev_pct = cached_percent;
    int prev_w = cached_text_w;
    cached_percent = pct;
    battery_percent_format(pct, cached_text);
    cached_text_w = measure_text(cached_text);
    return pct != prev_pct || cached_text_w != prev_w;
}

/* Mirrors CompositeView_FitChildren, adding space for the percentage text when
 * at least one battery icon child is visible. */
static void fit_view(void *view)
{
    int32_t count = RV_FIELD(view, View_child_count, int32_t);
    void *const *items = RV_FIELD(view, View_child_items, void *const *);
    int32_t min_t = 0, min_l = 0, max_b = 0, max_r = 0;
    int have = 0;
    for (int32_t i = 0; items && i < count; i++) {
        void *child = items[i];
        if (!child)
            continue;
        uint32_t flags = RV_FIELD(child, View_flags, uint32_t);
        if ((flags & 0x600u) == 0x600u || (flags & 0x1800u) == 0x1800u)
            continue;
        const int32_t *b = (const int32_t *)((const uint8_t *)child + View_bounds);
        if (b[2] <= b[0] || b[3] <= b[1])
            continue;
        if (!have) {
            min_t = b[0];
            min_l = b[1];
            max_b = b[2];
            max_r = b[3];
            have = 1;
        } else {
            if (b[0] < min_t)
                min_t = b[0];
            if (b[1] < min_l)
                min_l = b[1];
            if (b[2] > max_b)
                max_b = b[2];
            if (b[3] > max_r)
                max_r = b[3];
        }
    }
    int icon_h = have ? (max_b - min_t) : 0;
    int icon_w = have ? (max_r - min_l) : 0;
    int extra_w = (icon_w > 0 && cached_text_w > 0) ? (cached_text_w + BATTERY_ICON_GAP) : 0;
    int want_w = icon_w + extra_w;
    int want_h = icon_h;

    const int32_t *vb = (const int32_t *)((const uint8_t *)view + View_bounds);
    int cur_h = vb[2] - vb[0];
    int cur_w = vb[3] - vb[1];
    if (cur_h != want_h && View_HeightFollowsContent(view))
        View_SetHeight(view, want_h);
    if (cur_w != want_w && View_WidthFollowsContent(view))
        View_SetWidth(view, want_w);
}

static void refresh_all_views(void)
{
    int32_t count = RV_FIELD(PowerStatusView_Instances, PtrArray_count, int32_t);
    void *const *items =
        RV_FIELD(PowerStatusView_Instances, PtrArray_items, void *const *);
    if (!items)
        return;
    for (int32_t i = 0; i < count; i++) {
        void *view = items[i];
        if (!view)
            continue;
        if (stopping)
            CompositeView_FitChildren(view);
        else
            fit_view(view);
        View_InvalidateRect(view, (const int32_t *)((const uint8_t *)view + View_bounds));
    }
}

static rv_color resolve_text_color(void *view)
{
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    if (id == RES_StatusBarWhite_Battery_View)
        return rv_gfx_stock_text(0xff000000u);
    if (id == RES_StatusBar_Battery_View) {
        const uint8_t *bar = ResourceService_GetBitmap(UI_GetResourceService(),
                                                       RES_NowPlaying_StatusBar_Image);
        return battery_percent_dark_bar_color(bar, rv_gfx_color(RV_COLOR_TEXT),
                                              rv_gfx_color(RV_COLOR_BACKGROUND));
    }
    return BATTERY_DARK_BAR_STOCK_TEXT;
}

static uint32_t fit_children_hook(uintptr_t view_addr, const void *next)
{
    void *view = (void *)view_addr;
    if (stopping)
        return rv_hook_next(next, view_addr, 0, 0, 0, 0, 0);
    if (cached_percent == -2 || (cached_percent >= 0 && cached_text_w <= 0))
        update_cached_percent(view, 0);
    fit_view(view);
    return 0;
}

static uint32_t on_notify_hook(uintptr_t view_addr, const void *next)
{
    uint32_t result = rv_hook_next(next, view_addr, 0, 0, 0, 0, 0);
    if (stopping)
        return result;
    void *view = (void *)view_addr;
    if (update_cached_percent(view, 0))
        refresh_all_views();
    else
        fit_view(view);
    return result;
}

static uint32_t draw_hook(uintptr_t view_addr, uintptr_t draw_arg, uintptr_t clip_addr,
                          const void *next)
{
    uint32_t result = rv_hook_next(next, view_addr, draw_arg, clip_addr, 0, 0, 0);
    if (stopping)
        return result;
    void *view = (void *)view_addr;
    if (!View_IsVisible(view))
        return result;
    if (cached_percent == -2 || (cached_percent >= 0 && cached_text_w <= 0))
        update_cached_percent(view, 0);
    if (!cached_text[0] || cached_text_w <= 0)
        return result;

    const int32_t *vb = (const int32_t *)((const uint8_t *)view + View_bounds);
    int view_h = vb[2] - vb[0];
    int view_w = vb[3] - vb[1];
    /* Guard against drawing over the battery bitmap if not widened yet. */
    if (view_h <= 0 || view_w < cached_text_w + BATTERY_ICON_GAP + 10) {
        if (view_h > 0)
            fit_view(view);
        return result;
    }

    if (!ensure_font())
        return result;
    uint32_t gc[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(gc);
    View_BindGraphicsContext(view, gc);

    const int32_t *clip = (const int32_t *)clip_addr;
    if (clip) {
        int32_t *gc_clip =
            (int32_t *)((uint8_t *)gc + GraphicsContext_clip_top);
        if (!battery_percent_intersect_rect(gc_clip, clip)) {
            GraphicsContext_Destroy(gc);
            return result;
        }
    }

    rv_color c = resolve_text_color(view);
    uint8_t rgba[4] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c,
                       (uint8_t)(c >> 24)};
    int baseline = battery_percent_baseline(view_h, ink_h, cap_above);
    GraphicsContext_SetFont(gc, font);
    GraphicsContext_SetColor(gc, rgba);
    GraphicsContext_SetDrawMode(gc, GraphicsDrawMode_Text);
    GraphicsContext_SetTextPen(gc, 0, baseline);
    GraphicsContext_DrawUtf8(gc, cached_text);
    GraphicsContext_Destroy(gc);
    return result;
}

static void poll_tick(void *arg)
{
    (void)arg;
    if (stopping)
        return;
    if (update_cached_percent(NULL, 1))
        refresh_all_views();
}

static void setting_changed(uint16_t key)
{
    if (key != RV_SETTING_KEY_ALL || stopping)
        return;
    if (!poll_timer)
        poll_timer = rv_timer_start(self, POLL_MS, 1, poll_tick, NULL);
    int32_t count = RV_FIELD(PowerStatusView_Instances, PtrArray_count, int32_t);
    if (count > 0) {
        update_cached_percent(NULL, 1);
        refresh_all_views();
    }
}

static void unload(void)
{
    stopping = 1;
    rv_timer_cancel(self, &poll_timer);
    refresh_all_views();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_BuildNormal_call, preload_digits),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_Draw_slot, draw_hook),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_FitChildren_slot, fit_children_hook),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_OnNotify_slot, on_notify_hook),
};

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    RV_HOOKS(hooks),
    .setting_changed = setting_changed,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    battery_estimator_init(&estimator);
    return &descriptor;
}
