/* SPDX-License-Identifier: GPL-3.0-only */

/* Scripts: text in scripts Apple's fonts lack. Apple's scalable fonts take a
 * missing character's glyph from the script's outlines, drawn at the font's
 * size. Text holding a right-to-left script is drawn in visual order, cut at
 * its start when it overflows, and scrolls from the right in a marquee. A
 * script's outlines are read when its text first shows, or when Languages'
 * chosen language uses it. Apple's glyph pass then builds the characters
 * that have shown. */

#include "../languages/service.h"
#include "../shared/glyphs.h"
#include "bidi.h"
#include "font_glyphs.h"
#include "labels.h"
#include "marquee.h"
#include "osos-2.0.5.h"
#include "outlines.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "script_table.h"
#include "scripts.h"

enum {
    FIELD_BYTES = 768,
    MAX_FONT_SIZE = 80,
    READY_POLLS = 20,
    READY_POLL_MS = 250,
    SLOW_POLL_MS = 1000
};

static rv_extension_handle self;
static uint8_t wanted[SCRIPT_COUNT]; /* text in the script has shown */
/* The characters that have shown, a bit each from the script's first. */
static uint8_t seen[SCRIPT_COUNT][SCRIPT_MAX_SPAN / 8];
/* Loaded outlines whose shown characters wait for their strikes. */
static uint8_t stale[SCRIPT_COUNT];
static int timer_armed;
static uint32_t polls;
static struct label_cache *labels;

void *bidi_allocate(size_t bytes)
{
    return rv_alloc(self, bytes);
}

void bidi_free(void *block)
{
    if (block)
        rv_free(self, block);
}

static int has_shown(int script, uint32_t cp)
{
    uint32_t bit = cp - scripts[script].first;
    return seen[script][bit >> 3] >> (bit & 7) & 1;
}

/* 1 when the script's outlines are in memory. */
static int load(int script)
{
    if (outlines_loaded(script))
        return 1;
    if (!outlines_load(self, script))
        return 0;
    if (!labels) {
        labels = rv_alloc(self, sizeof *labels);
        if (labels)
            memset(labels, 0, sizeof *labels);
    }
    stale[script] = 1;
    return 1;
}

/* Adds the characters that have shown and have a glyph. */
static void add_characters(void *set)
{
    for (int s = 0; s < SCRIPT_COUNT; s++) {
        if (!outlines_loaded(s))
            continue;
        for (uint32_t cp = scripts[s].first; cp <= scripts[s].last; cp++)
            if (has_shown(s, cp) && outlines_glyph(s, cp) >= 0)
                BitSet_Set(set, cp, 1);
    }
}

static void load_wanted(void *arg);

/* 1 when the timer runs. */
static int arm(uint32_t ms)
{
    if (!timer_armed)
        timer_armed = rv_timer_start(self, ms, 0, load_wanted, NULL) != NULL;
    return timer_armed;
}

/* A timer the heap has no room for leaves the script unwanted. */
static void want(int script)
{
    if (script < 0 || wanted[script] || !arm(1))
        return;
    wanted[script] = 1;
}

/* The chosen language's script, when Languages runs. UI task: the service
 * table lasts while Languages is loaded. */
static void want_ui_script(void)
{
    const struct languages_service *languages = rv_extension_service(LANGUAGES_ID);
    if (languages)
        want(script_named(languages->script()));
}

static uintptr_t method(void *object, uint32_t offset)
{
    return RV_FIELD(RV_FIELD(object, 0, void *), offset, uintptr_t);
}

/* As the core builds its text pools: every open font up to MAX_FONT_SIZE
 * gets the characters in its glyph set and builds them as an append strike.
 * Apple's screens and the importer's sets stay as they are. */
static void append_glyphs(void)
{
    void *list = (void *)FontCache_Instance[2];
    if (!list)
        return;
    uint32_t count = RV_FIELD(list, Array_count, uint32_t);
    for (uint32_t i = 0; i < count; i++) {
        void *entry = NULL;
        if (!((int (*)(void *, int, void *))method(list, Array_get_method))(
                list, (int)i, &entry) ||
            !entry || RV_FIELD(entry, ScaledFontEntry_size, int16_t) > MAX_FONT_SIZE)
            continue;
        void *font = RV_FIELD(entry, ScaledFontEntry_font, void *);
        if (!font ||
            !((int (*)(void *))method(font, Font_uses_glyph_set_method))(font) ||
            !((int (*)(void *))method(font, Font_open_method))(font))
            continue;
        void *set = ((void *(*)(void *))method(font, Font_glyph_set_method))(font);
        if (!set)
            continue;
        add_characters(set);
        uint32_t built = 0;
        ((int (*)(void *, uint32_t, uint32_t *))method(font, Font_build_glyphs_method))(
            font, GlyphStrikeKind_Append, &built);
    }
    FontCache_BuildAllGlyphs(GlyphStrikeKind_Append);
}

/* UI task. Reads the wanted outlines, then builds their characters once
 * Apple's glyph pass is done. */
static void load_wanted(void *arg)
{
    (void)arg;
    timer_armed = 0;
    want_ui_script();
    int rebuild = 0;
    for (int s = 0; s < SCRIPT_COUNT; s++) {
        /* A full heap leaves the script unwanted, for the next string to retry. */
        if (wanted[s] && !load(s))
            wanted[s] = 0;
        rebuild |= stale[s];
    }
    if (!rebuild)
        return;
    void *model = UI_GetSelectionModel();
    if (!model || !SelectionModel_GlyphsReady(model)) {
        arm(++polls <= READY_POLLS ? READY_POLL_MS : SLOW_POLL_MS);
        return;
    }
    polls = 0;
    append_glyphs();
    for (int s = 0; s < SCRIPT_COUNT; s++)
        stale[s] = 0;
    rv_ui_redraw(self);
}

/* Apple's later passes rebuild each font's set with the loaded scripts'
 * characters. Any task. */
static uint32_t build_glyphs(uint32_t preloader, uint32_t kind, uint32_t incremental,
                             const void *next)
{
    int any = 0;
    for (int s = 0; s < SCRIPT_COUNT; s++)
        any |= outlines_loaded(s);
    if (any)
        preload_glyphs((void *)preloader, incremental, NULL, add_characters);
    return rv_hook_next(next, preloader, kind, incremental, 0, 0, 0);
}

/* A character of a script: once the draw unwinds, the script's outlines are
 * read, and a character that shows for the first time gets its glyphs. */
static void see(uint32_t cp)
{
    int s = script_of(cp);
    if (s < 0)
        return;
    want(s);
    if (has_shown(s, cp)) {
        if (stale[s])
            arm(1); /* Retry if the timer could not be allocated. */
        return;
    }
    uint32_t bit = cp - scripts[s].first;
    seen[s][bit >> 3] |= (uint8_t)(1u << (bit & 7));
    if (outlines_loaded(s)) {
        stale[s] = 1;
        arm(1);
    }
}

static void observe(const char *text)
{
    if (!text)
        return;
    for (size_t i = 0; i < FIELD_BYTES && text[i]; i++) {
        unsigned lead = (unsigned char)text[i];
        if (lead < 0xc0 || lead >= 0xf0)
            continue;
        unsigned width = lead < 0xe0 ? 2 : 3;
        uint32_t cp = lead & (0x7f >> width);
        unsigned n = 1;
        for (; n < width && i + n < FIELD_BYTES; n++) {
            unsigned byte = (unsigned char)text[i + n];
            if ((byte & 0xc0) != 0x80)
                break;
            cp = cp << 6 | (byte & 0x3f);
        }
        if (n == width)
            see(cp);
    }
}

struct marquee_draw {
    uint32_t graphics;
    int32_t bounds[4];
};

static struct marquee_draw *rtl_marquee;

/* Apple lays out the reordered string. Its renderer draws the shortened
 * string with the view's styling. */
static const char *fit_right(void *graphics, char *display, int width)
{
    /* draw_text already measured the full string and found overflow. */
    if (GraphicsContext_MeasureUtf8(graphics, "…") > width)
        return "";

    size_t remaining = strlen(display);
    char *start = display;
    do {
        char *suffix = (char *)bidi_skip_cluster(start, remaining);
        remaining -= suffix - start;
        start = suffix;
        memcpy(start - 3, "…", 3);
    } while (remaining && GraphicsContext_MeasureUtf8(graphics, start - 3) > width);
    return start - 3;
}

static uint32_t draw_text(uint32_t view, uint32_t text, uint32_t style,
                          const void *next)
{
    const char *logical = (const char *)(uintptr_t)text;
    observe(logical);
    char visual[FIELD_BYTES + 3];
    const char *display = label_visual(labels, logical, visual + 3, FIELD_BYTES);
    if (display == logical)
        return rv_hook_next(next, view, text, style, 0, 0, 0);

    if (!bidi_starts_rtl(logical, FIELD_BYTES))
        return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);

    uint8_t *native = (void *)(uintptr_t)view;
    void *graphics = native + TextView_context;
    int32_t rect[4];
    View_GetLocalContentRect(native, rect);
    int width = rect[3] - rect[1];
    View_BindGraphicsContext(native, graphics);
    if (width <= 0 || GraphicsContext_MeasureUtf8(graphics, display) <= width)
        return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);

    if (native[TextView_align] == TextAlign_Center || rtl_marquee) {
        size_t remaining = strlen(display);
        do {
            const char *suffix = bidi_skip_cluster(display, remaining);
            remaining -= suffix - display;
            display = suffix;
        } while (remaining && GraphicsContext_MeasureUtf8(graphics, display) > width);
        if (native[TextView_align] == TextAlign_Center)
            return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);
    } else {
        display = fit_right(graphics, visual + 3, width);
    }
    uint8_t alignment = native[TextView_align];
    native[TextView_align] = TextAlign_Right;
    uint32_t result = rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);
    native[TextView_align] = alignment;
    return result;
}

/* MarqueeTextView_SetText keeps the logical string for change detection and
 * a string per line. Only the line's rasterizer needs visual order. */
static RV_ARM uint32_t set_marquee_text(uint32_t string, const void *next)
{
    uint32_t original = rv_hook_next(next, string, 0, 0, 0, 0, 0);
    observe((const char *)(uintptr_t)original);
    char visual[FIELD_BYTES];
    if (bidi_visual((const char *)(uintptr_t)original, visual, sizeof(visual)) !=
        visual)
        return original;
    NativeString_AssignUtf8((void *)(uintptr_t)string, visual);
    return rv_hook_next(next, string, 0, 0, 0, 0, 0);
}

/* Fade glyph coverage before the native copy. The destination may have a
 * different depth, origin or clip. Only change the mask for the synchronous
 * copy, restoring it before another frame can use the cached line. */
static uint32_t copy_faded(uint32_t graphics, const void *next, uint32_t cache,
                           const int32_t *from, const int32_t *to, int32_t left,
                           uint32_t alpha, uint32_t mode)
{
    int32_t first = to[1] > left ? to[1] : left;
    int32_t end = to[3] < left + FADE_COLUMNS ? to[3] : left + FADE_COLUMNS;
    int32_t rows = from[2] - from[0];
    int32_t x = from[1] + (first - to[1]);
    struct saved_mask saved;
    uint8_t *pixels = NULL;
    int32_t stride = 0;
    if (first < end && rows > 0 && rows <= MAX_MASK_ROWS &&
        x >= 0 && x + (end - first) <= from[3] && from[0] >= 0) {
        const uint8_t *ctx = (const void *)(uintptr_t)cache;
        const uint8_t *bitmap;
        memcpy(&bitmap, ctx + GraphicsContext_bitmap, sizeof bitmap);
        if (bitmap) {
            const int32_t *bounds = (const void *)(bitmap + Bitmap_bounds);
            int32_t bits;
            uint16_t format;
            memcpy(&bits, bitmap + Bitmap_bits_per_pixel, sizeof bits);
            memcpy(&format, bitmap + Bitmap_format, sizeof format);
            memcpy(&stride, bitmap + Bitmap_stride, sizeof stride);
            if (bits == 8 && format == 8 && bounds[0] == 0 && bounds[1] == 0 &&
                from[2] <= bounds[2] && x + (end - first) <= bounds[3] &&
                stride >= bounds[3])
                memcpy(&pixels, bitmap + Bitmap_pixels, sizeof pixels);
        }
    }
    if (pixels) {
        pixels += from[0] * stride + x;
        fade_mask(&saved, pixels, stride, rows, first - left, end - first);
    }
    uint8_t *ctx = (void *)(uintptr_t)graphics;
    uint8_t saved_mode = ctx[GraphicsContext_mode];
    if (saved_mode == 0x23)
        GraphicsContext_SetDrawMode(ctx, GraphicsDrawMode_Text);
    uint32_t result = rv_hook_next(next, graphics, cache, (uintptr_t)from,
                                   (uintptr_t)to, alpha, mode);
    if (saved_mode == 0x23)
        GraphicsContext_SetDrawMode(ctx, saved_mode);
    if (pixels)
        restore_mask(&saved, pixels, stride, rows, end - first);
    return result;
}

static uint32_t draw_marquee(uint32_t view, uint32_t text, uint32_t style,
                             const void *next)
{
    uint8_t *native = (void *)(uintptr_t)view;
    const char *logical = (const void *)(uintptr_t)text;
    observe(logical);
    struct marquee_draw draw = {.graphics = view + TextView_context};
    struct marquee_draw *previous = rtl_marquee;
    rtl_marquee = NULL;

    if (bidi_rtl_length(logical, FIELD_BYTES) &&
        bidi_starts_rtl(logical, FIELD_BYTES)) {
        View_GetLocalContentRect(native, draw.bounds);
        rtl_marquee = &draw;
    }
    uint32_t result = rv_hook_next(next, view, text, style, 0, 0, 0);
    rtl_marquee = previous;
    return result;
}

/* Mirrors the source window and the placement of each copy. The cached glyph
 * pixels are in visual order. Apple's controller keeps the offset, gap,
 * delays, redraws, wrap and reset. `cache` is a line's cache context. */
static uint32_t blit_marquee(uint32_t graphics, uint32_t cache, uint32_t source,
                             uint32_t destination, const void *next, uint32_t alpha,
                             uint32_t mode)
{
    if (!rtl_marquee || rtl_marquee->graphics != graphics)
        return rv_hook_next(next, graphics, cache, source, destination, alpha, mode);

    const int32_t *bounds =
        (const void *)(uintptr_t)(cache + MarqueeLine_cache_bounds - MarqueeLine_cache);
    const int32_t *src = (const void *)(uintptr_t)source;
    const int32_t *dst = (const void *)(uintptr_t)destination;
    if (src[1] == bounds[1] + rtl_marquee->bounds[1] &&
        dst[1] == rtl_marquee->bounds[1] && dst[3] == rtl_marquee->bounds[3]) {
        /* At rest, show the rightmost window of the cached line. */
        int32_t cache_width = bounds[3] - bounds[1];
        int32_t view_width = dst[3] - dst[1];
        if (cache_width > view_width) {
            int32_t start = bounds[1] + cache_width - view_width;
            int32_t slice[4] = {src[0], start, src[2], start + view_width};
            return copy_faded(graphics, next, cache, slice, dst, dst[1], alpha, mode);
        }
        return rv_hook_next(next, graphics, cache, source, destination, alpha,
                            mode);
    }
    int32_t cache_axis = bounds[1] + bounds[3];
    int32_t view_axis = rtl_marquee->bounds[1] + rtl_marquee->bounds[3];
    /* The wrap blit supplies the full cache as its source and relies on
     * destination clipping. Select the visible slice before reflecting it. */
    int32_t source_right = src[1] + dst[3] - dst[1];
    if (source_right > src[3])
        source_right = src[3];
    int32_t from[4] = {src[0], cache_axis - source_right, src[2], cache_axis - src[1]};
    int32_t to[4] = {dst[0], view_axis - dst[3], dst[2], view_axis - dst[1]};

    /* Preserve the blank native gap outside the cached glyph bitmap. */
    if (from[1] < bounds[1]) {
        to[1] += bounds[1] - from[1];
        from[1] = bounds[1];
    }
    if (from[3] > bounds[3]) {
        to[3] -= from[3] - bounds[3];
        from[3] = bounds[3];
    }
    if (from[1] >= from[3])
        return 0;
    return copy_faded(graphics, next, cache, from, to, rtl_marquee->bounds[1],
                      alpha, mode);
}

static int supports(const char *script)
{
    return script && script_named(script) >= 0;
}

static const struct scripts_service service = {supports};

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_TextView_DrawString_entry, draw_text),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_SetText_GetUtf8_call, set_marquee_text),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_slot, draw_marquee),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyVisibleRect_call, blit_marquee),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyWrappedRect_call, blit_marquee),
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_BuildNormal_call, build_glyphs),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphIndex_slot, font_glyphs_index),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphMetrics_slot, font_glyphs_metrics),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_RenderGlyph_slot, font_glyphs_render),
};

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    RV_HOOKS(hooks),
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    /* The timer runs after boot. A Hebrew string drawn before the chosen
     * language is known arms it again. */
    arm(1);
    return &descriptor;
}
