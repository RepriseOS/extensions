/* SPDX-License-Identifier: GPL-3.0-only */

/* Battery percentage in the status bar.
 *
 * Every status bar template holds a PowerStatusView (`psts`) anchored to the
 * right edge of the bar, with PlayStatus, Lock and the screen title chained to
 * its left edge. Sizing it to the label and optional icon lets Apple position
 * the other views.
 *
 * The estimator averages PCF50635 ADC readings. For a minute after a start, a wake
 * and a charger event it takes one every 2 s, then one as the clock's minute changes,
 * also in the dark.
 * It resets on charger transitions, interpolates the iPod Classic charge and
 * discharge curves and applies hysteresis. */

#include "osos-2.0.5.h"
#include "percent.h"
#include "../shared/glyphs.h"
#include "rv_api.h"
#include "rv_events.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

enum {
    FONT_SIZE = 0x36, /* Helvetica bold, matched to the 13 px battery body */
    CHILD_PLUG = 27,  /* StatusBar*_Battery_Image_Plug (fully charged) */
    CHARGE_UI_CHARGING = 1,
    CHARGE_UI_FULL = 3,
    SETTLE_MS = 2000,
    PROBE_W = 96,
    PROBE_H = 16,
    PROBE_BASELINE = 13,
    KEY_SHOW_ICON = 1,
    KEY_SHOW_SYMBOL,
};

static rv_extension_handle self;
static struct rv_timer *settle_timer;
static unsigned settle_left; /* samples of the settle timer */
static int stopping;

static int show_icon = 1;
static int show_symbol = 1;

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_SHOW_ICON, RV_TEXT(show_icon), 1),
    RV_SETTING_BOOL(KEY_SHOW_SYMBOL, RV_TEXT(show_symbol), 1),
};

static const struct rv_row rows[] = {
    RV_ROW_SETTING(RV_TEXT(show_icon), KEY_SHOW_ICON),
    RV_ROW_SETTING(RV_TEXT(show_symbol), KEY_SHOW_SYMBOL),
};

static const struct rv_screen screens[] = {
    RV_SCREEN_LIST("battery-percentage", RV_TEXT(battery_display), rows,
                   .layout = RV_LAYOUT_FULL),
};

/* Appearance integration adapted from Soupla's Battery Percentage (PR #65). */
static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LEGAL,
                  RV_ROW_PUSH(RV_TEXT(battery_display), "battery-percentage"),
                  .host = "appearance", .host_screen = "appearance",
                  .host_after = "now-playing-cover",
                  .pane = RV_PANE(.caption = RV_TEXT(customize_display),
                                  .bitmap = RV_BITMAP("settings-battery-percentage"))),
};

static uint32_t font[2];
static const char glyphs[] = "0123456789%";
static uint8_t glyph_x[sizeof glyphs];
static _Alignas(4) uint8_t glyph_mask[BMap_payload + PROBE_W * PROBE_H];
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

static void init_bitmap(uint8_t *b, uint16_t format, int depth)
{
    int stride = PROBE_W * depth / 8;
    memset(b, 0, BMap_payload);
    put_u16(b + BMap_format, format);
    put_u16(b + BMap_stride, stride);
    b[BMap_depth] = depth;
    put_u32(b + BMap_bounds + 8, PROBE_H);
    put_u32(b + BMap_bounds + 12, PROBE_W);
    put_u32(b + BMap_payload_bytes, stride * PROBE_H);
}

/* Disk mode closes Apple's fonts. Keep each glyph's coverage and advance so
 * changes in charge can still be drawn with the current theme colour. */
static int cache_glyphs(void)
{
    if (ink_h)
        return 1;
    if (!font[0])
        return 0;

    uint32_t gc[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(gc);
    GraphicsContext_SetFont(gc, font);
    int width = 0;
    for (unsigned i = 0; glyphs[i]; i++) {
        char ch[] = {glyphs[i], 0};
        int advance = GraphicsContext_MeasureUtf8(gc, ch);
        if (advance <= 0 || advance > PROBE_W - width) {
            GraphicsContext_Destroy(gc);
            return 0;
        }
        width += advance;
        glyph_x[i + 1] = width;
    }
    GraphicsContext_Destroy(gc);

    const uint32_t payload = PROBE_W * PROBE_H * 4u;
    uint8_t *scratch = rv_alloc(self, BMap_payload + payload);
    if (!scratch)
        return 0;
    init_bitmap(scratch, BMapFormat_BGRA8888, 32);
    uint8_t *pixels = scratch + BMap_payload;
    memset(pixels, 0xff, payload);

    uint32_t bmp[Bitmap_bytes / 4];
    Bitmap_Construct(bmp);
    GraphicsContext_InitFromBitmapResource(gc, bmp, scratch);
    static const uint8_t black[4] = {0, 0, 0, 0xff};
    GraphicsContext_SetFont(gc, font);
    GraphicsContext_SetColor(gc, black);
    GraphicsContext_SetDrawMode(gc, GraphicsDrawMode_Text);
    for (unsigned i = 0; glyphs[i]; i++) {
        char ch[] = {glyphs[i], 0};
        GraphicsContext_SetTextPen(gc, glyph_x[i], PROBE_BASELINE);
        GraphicsContext_DrawUtf8(gc, ch);
    }
    GraphicsContext_Destroy(gc);
    Bitmap_Destroy(bmp);

    init_bitmap(glyph_mask, BMapFormat_Mask8, 8);
    int top;
    int height = battery_glyph_mask(pixels, glyph_mask + BMap_payload, PROBE_W, PROBE_H,
                                    glyph_x, sizeof glyphs - 1, &top);
    rv_free(self, scratch);
    if (!height)
        return 0;

    cap_above = PROBE_BASELINE - top;
    ink_h = height;
    return 1;
}

static void add_digits(void *set)
{
    BitSet_AddUtf8(set, glyphs);
}

/* Let Apple build the glyphs. Status bar callbacks can run during preload. */
static uint32_t preload_digits(uint32_t preloader, uint32_t kind, uint32_t incremental,
                               const void *next)
{
    if (!font[0])
        Font_Construct(font, "Helvetica", FONT_SIZE, FontStyle_Bold);
    if (font[0] && !ink_h)
        preload_glyphs((void *)preloader, incremental, (void *)font[0], add_digits);
    return rv_hook_next(next, preloader, kind, incremental, 0, 0, 0);
}

/* A null destination measures the same glyphs that will be drawn. */
static int layout_text(void *dst, int baseline)
{
    uint32_t bmp[Bitmap_bytes / 4], src[GraphicsContext_bytes / 4];
    if (dst) {
        Bitmap_Construct(bmp);
        GraphicsContext_InitFromBitmapResource(src, bmp, glyph_mask);
    }

    int x = 0;
    int y = baseline - PROBE_BASELINE;
    for (const char *p = cached_text; *p; p++) {
        int i = *p == '%' ? 10 : *p - '0';
        int w = glyph_x[i + 1] - glyph_x[i];
        if (dst) {
            int32_t from[] = {0, glyph_x[i], PROBE_H, glyph_x[i + 1]};
            int32_t to[] = {y, x, y + PROBE_H, x + w};
            GraphicsContext_CopyRect(dst, src, from, to, 255, 0);
        }
        x += w;
    }
    if (dst) {
        GraphicsContext_Destroy(src);
        Bitmap_Destroy(bmp);
    }
    return x;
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
    int32_t count = RV_FIELD(PowerStatusView_Instances, Array_count, int32_t);
    void *const *items =
        RV_FIELD(PowerStatusView_Instances, Array_storage, void *const *);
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
    uint32_t state = Power_GetChargeState();
    if (state == CHARGE_UI_FULL)
        return BATTERY_MODE_FULL;
    if (state == CHARGE_UI_CHARGING)
        return BATTERY_MODE_CHARGING;
    return BATTERY_MODE_DISCHARGING;
}

/* When to read the voltage: once the charger's state differs, or for the average. */
enum take { TAKE_CHANGE, TAKE_SETTLE, TAKE_MINUTE };

static void settle_tick(void *arg);

static void settle(void)
{
    settle_left = BATTERY_SETTLE_SAMPLES;
    if (!settle_timer)
        settle_timer = rv_timer_repeat(self, SETTLE_MS, settle_tick, NULL);
}

static int read_percent(void *hint_view, enum take take)
{
    uint8_t mode = read_charge_mode(hint_view);
    if (take == TAKE_CHANGE && estimator.initialized && mode == estimator.mode)
        return estimator.displayed;
    if (estimator.initialized && mode != estimator.mode)
        settle();

    uint32_t raw = 0;
    int adc_ok = (Battery_ReadAdc(&raw) == 0 && raw <= BATTERY_ADC_MAX);
    int pct = battery_estimator_step(&estimator, raw, adc_ok, mode, take == TAKE_MINUTE);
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
static int update_cached_percent(void *hint_view, enum take take)
{
    int pct = read_percent(hint_view, take);
    if (pct == cached_percent && (pct < 0 || cached_text_w > 0))
        return 0;
    int prev_pct = cached_percent;
    int prev_w = cached_text_w;
    cached_percent = pct;
    battery_percent_format(pct, show_symbol, cached_text);
    cached_text_w = 0;
    if (pct >= 0 && cache_glyphs())
        cached_text_w = layout_text(NULL, 0);
    return pct != prev_pct || cached_text_w != prev_w;
}

/* Keep the stock children's visibility intact for charge state detection. */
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
    int want_w = icon_w;
    if (icon_w > 0 && cached_text_w > 0) {
        want_w = cached_text_w;
        if (show_icon)
            want_w += icon_w + BATTERY_ICON_GAP;
    }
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
    int32_t count = RV_FIELD(PowerStatusView_Instances, Array_count, int32_t);
    void *const *items =
        RV_FIELD(PowerStatusView_Instances, Array_storage, void *const *);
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

static rv_color resolve_text_color(uint32_t id)
{
    if (id == RES_StatusBarWhite_Battery)
        return rv_gfx_stock_text(0xff000000u);
    if (id == RES_NowPlaying_Battery_ImageView) {
        const uint8_t *bar = ResourceService_GetBitmap(UI_GetResourceService(),
                                                       RES_NowPlaying_StatusBar_Image);
        return battery_percent_dark_bar_color(bar, rv_gfx_color(RV_COLOR_ROLE_TEXT),
                                              rv_gfx_color(RV_COLOR_ROLE_BACKGROUND));
    }
    return BATTERY_DARK_BAR_STOCK_TEXT;
}

static uint32_t fit_children_hook(uintptr_t view_addr, const void *next)
{
    void *view = (void *)view_addr;
    if (stopping)
        return rv_hook_next(next, view_addr, 0, 0, 0, 0, 0);
    if (cached_percent == -2 || (cached_percent >= 0 && cached_text_w <= 0))
        update_cached_percent(view, TAKE_CHANGE);
    fit_view(view);
    return 0;
}

static uint32_t on_notify_hook(uintptr_t view_addr, const void *next)
{
    uint32_t result = rv_hook_next(next, view_addr, 0, 0, 0, 0, 0);
    if (stopping)
        return result;
    void *view = (void *)view_addr;
    if (update_cached_percent(view, TAKE_CHANGE))
        refresh_all_views();
    else
        fit_view(view);
    return result;
}

static uint32_t draw_hook(uintptr_t view_addr, uintptr_t draw_arg, uintptr_t clip_addr,
                          const void *next)
{
    void *view = (void *)view_addr;
    if (stopping || !View_IsVisible(view))
        return rv_hook_next(next, view_addr, draw_arg, clip_addr, 0, 0, 0);
    if (cached_percent == -2 || (cached_percent >= 0 && cached_text_w <= 0))
        update_cached_percent(view, TAKE_CHANGE);

    if (cached_text_w <= 0)
        return rv_hook_next(next, view_addr, draw_arg, clip_addr, 0, 0, 0);

    uint32_t result = 0;
    if (show_icon)
        result = rv_hook_next(next, view_addr, draw_arg, clip_addr, 0, 0, 0);

    const int32_t *vb = (const int32_t *)((const uint8_t *)view + View_bounds);
    int view_h = vb[2] - vb[0];
    int view_w = vb[3] - vb[1];
    /* Guard against drawing over the battery bitmap if not widened yet. */
    int min_w = cached_text_w + (show_icon ? BATTERY_ICON_GAP + 10 : 0);
    if (view_h <= 0 || view_w < min_w) {
        if (view_h > 0)
            fit_view(view);
        return result;
    }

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

    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    rv_color c = resolve_text_color(id);
    uint8_t rgba[4] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c,
                       (uint8_t)(c >> 24)};
    int baseline = battery_percent_baseline(view_h, ink_h, cap_above);
    GraphicsContext_SetDrawMode(gc, GraphicsDrawMode_Text);
    if (battery_percent_engraved(id, rv_gfx_color(RV_COLOR_ROLE_BACKGROUND))) {
        /* TextView_DrawString paints the engraved underlay one pixel lower. */
        static const uint8_t highlight[4] = {0xdd, 0xdd, 0xdd, 0xff};
        GraphicsContext_SetColor(gc, highlight);
        layout_text(gc, baseline + 1);
    }
    GraphicsContext_SetColor(gc, rgba);
    layout_text(gc, baseline);
    GraphicsContext_Destroy(gc);
    return result;
}

static void sample(enum take take)
{
    if (update_cached_percent(NULL, take))
        refresh_all_views();
}

static void settle_tick(void *arg)
{
    (void)arg;
    if (!--settle_left)
        rv_timer_stop(self, &settle_timer);
    sample(TAKE_SETTLE);
}

static void event(uint32_t event, uint32_t value)
{
    static int started;
    static uint32_t last;
    if (event == RV_EVENT_MINUTE) {
        /* It also comes as the screen lights up, with the same value. */
        int same = started && value == last;
        last = value;
        if (same)
            return;
        if (started) {
            if (!settle_timer)
                sample(TAKE_MINUTE);
            return;
        }
        started = 1;
    }
    settle();
    if (event == RV_EVENT_POWER)
        sample(TAKE_CHANGE);
}

static void setting_changed(uint16_t key)
{
    if (stopping)
        return;
    if (key != RV_SETTING_KEY_ALL && key != KEY_SHOW_ICON && key != KEY_SHOW_SYMBOL)
        return;

    show_icon = rv_setting_int_get(self, KEY_SHOW_ICON);
    show_symbol = rv_setting_int_get(self, KEY_SHOW_SYMBOL);
    cached_text_w = 0;

    int32_t count = RV_FIELD(PowerStatusView_Instances, Array_count, int32_t);
    if (count > 0) {
        update_cached_percent(NULL, key == RV_SETTING_KEY_ALL ? TAKE_SETTLE : TAKE_CHANGE);
        refresh_all_views();
    }
}

static void unload(void)
{
    stopping = 1;
    rv_timer_stop(self, &settle_timer);
    refresh_all_views();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_BuildNormal_call, preload_digits),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_Draw_slot, draw_hook),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_FitChildren_slot, fit_children_hook),
    RV_HOOK_FILTER(RV_SITE_PowerStatusView_OnNotify_slot, on_notify_hook),
};

RV_DESCRIPTOR(descriptor, RV_HOOKS(hooks), RV_SETTINGS(settings), RV_SCREENS(screens),
              RV_ENTRIES(entries), .setting_changed = setting_changed,
              .unload = unload, .event = event);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    battery_estimator_init(&estimator);
    return &descriptor;
}
