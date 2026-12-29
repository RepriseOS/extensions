/* SPDX-License-Identifier: GPL-3.0-only */

/* Scripts: text in scripts Apple's fonts lack. Apple's scalable fonts take a
 * missing character's glyph from the script's outlines, drawn at the font's
 * size; the module `bidi` does that. Text holding a right-to-left script is
 * drawn in visual order, cut at its start when it overflows, and scrolls from
 * the right in a marquee. A script's outlines are read when its text first
 * shows, or when Languages' chosen language uses it. Apple's glyph pass then
 * builds the characters that have shown. */

#include "../languages/service.h"
#include "../shared/glyphs.h"
#include "../shared/text_views.h"
#include "bidi.h"
#include "bidi_service.h"
#include "emoji.h"
#include "rv_menus.h"
#include "labels.h"
#include "list_preload.h"
#include "marquee.h"
#include "osos-2.0.5.h"
#include "outlines.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "script_table.h"
#include "scripts.h"
#include "wrapped.h"

enum {
    KEY_EMOJI = 1,
    KEY_RTL, /* right-to-left text has shown: the bidi module loads at boot */
    MAX_FONT_SIZE = 80,
    READY_POLLS = 20,
    READY_POLL_MS = 250,
    SLOW_POLL_MS = 1000,
    RETRY_ROOM = 64 * 1024,
    OUTLINES_ROOM = 8 * 1024 /* more than any script's outlines */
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
/* A read of the package failed, with the most bytes free on the heap at such a
 * failure. */
static int held;
static uint32_t held_free;

/* The read of a script's outlines off the UI task, with loads to follow. */
static struct {
    struct rv_file *file;
    uint8_t *data;
    uint32_t bytes; /* read, 0 until then */
    uint32_t got;   /* what the file task read */
    int script;
} ahead;

static int unordered; /* the views may hold text set before the bidi module loaded */

/* After a failure the package is read again when disk mode ends, or once the
 * heap has more room and the disk is powered. */
static int may_read(void)
{
    uint32_t powered = 0;
    if (!held)
        return 1;
    if (rv_heap_free_bytes() < held_free + RETRY_ROOM)
        return 0;
    Disk_GetPowerState(&powered);
    return powered != 0;
}

static void hold(void)
{
    uint32_t bytes = rv_heap_free_bytes();
    if (!held || bytes > held_free)
        held_free = bytes;
    held = 1;
}

static int has_shown(int script, uint32_t cp)
{
    uint32_t bit = cp - scripts[script].first;
    return seen[script][bit >> 3] >> (bit & 7) & 1;
}

/* 1 when the bidi module is loaded, which holds the outlines too. It stays, and
 * loads at boot from then on. */
static int load_bidi(void)
{
    if (bidi_loaded())
        return 1;
    if (rv_module_load(self, BIDI_MODULE) != RV_OK)
        return 0;
    bidi_link(rv_module_service(self, BIDI_MODULE));
    unordered = bidi_wanted();
    if (!rv_setting_int_get(self, KEY_RTL))
        rv_setting_int_set(self, KEY_RTL, 1);
    return bidi_loaded();
}

/* 1 when the script's outlines were read ahead. They move to a block of their
 * size. */
static int keep_ahead(int script)
{
    if (!ahead.bytes || ahead.script != script)
        return 0;
    uint8_t *data = rv_alloc(self, ahead.bytes);
    if (!data)
        return 0;
    memcpy(data, ahead.data, ahead.bytes);
    return outlines_keep(self, script, data, ahead.bytes);
}

/* 1 when the script's outlines are in memory. */
static int load(int script)
{
    if (outlines_loaded(script))
        return 1;
    if (!load_bidi() || (!keep_ahead(script) && !outlines_load(self, script)))
        return 0;
    if (!labels && scripts[script].rtl) {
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
        timer_armed = rv_timer_start(self, ms, load_wanted, NULL) != NULL;
    return timer_armed;
}

/* A timer the heap has no room for leaves the script unwanted. */
static void want(int script)
{
    if (script < 0 || wanted[script] || !may_read() || !arm(1))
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
    return RV_METHOD(object, offset, uintptr_t);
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

/* Text a view was given in its stored order is set again in visual order. */
static void show_text(void)
{
    void *root = unordered ? UI_GetRootView() : NULL;
    if (root) {
        text_views_forget(root);
        unordered = 0;
    }
    rv_ui_redraw(self);
}

static int needs_bidi(void)
{
    return !bidi_loaded() && (bidi_wanted() || rv_setting_int_get(self, KEY_RTL));
}

/* What the shown text and the settings ask for, 0 when a read failed. */
static int read_wanted(void)
{
    if (needs_bidi() && !load_bidi())
        return 0;
    for (int s = 0; s < SCRIPT_COUNT; s++)
        if (wanted[s] && !load(s))
            return 0;
    return 1;
}

static int reads_due(void)
{
    int due = needs_bidi();
    for (int s = 0; s < SCRIPT_COUNT; s++)
        due |= wanted[s] && !outlines_loaded(s);
    return due;
}

static void load_and_build(int disk_runs);

static void end_ahead(void)
{
    if (ahead.file)
        rv_file_close(self, ahead.file);
    if (ahead.data)
        rv_free(self, ahead.data);
    ahead.file = NULL;
    ahead.data = NULL;
    ahead.bytes = 0;
}

/* On the core's file task. */
static int ahead_work(void *arg)
{
    (void)arg;
    return rv_file_read(self, ahead.file, ahead.data, OUTLINES_ROOM, &ahead.got);
}

/* UI task. What the read did not bring loads on the UI task. */
static void ahead_read(void *arg, int result)
{
    (void)arg;
    ahead.bytes = result == RV_OK ? ahead.got : 0;
    load_and_build(1);
    end_ahead();
}

/* A load on the UI task would hold the screen while the disk spins up. The
 * outlines are read off it. The bidi module can only load on it, so the read
 * also goes ahead of the module: it wakes the disk, and the firmware then has
 * the package's place on the disk in memory. 0 when the read could not start. */
static int read_ahead(void)
{
    if (ahead.file)
        return 1;
    ahead.script = 0;
    for (int s = SCRIPT_COUNT - 1; s >= 0; s--)
        if (wanted[s] && !outlines_loaded(s))
            ahead.script = s;
    char name[32];
    rv_format(name, sizeof name, "asset:%s", scripts[ahead.script].asset);
    ahead.data = rv_alloc(self, OUTLINES_ROOM);
    if (ahead.data && rv_file_open(self, name, RV_FILE_READ, &ahead.file) == RV_OK &&
        rv_file_async(self, RV_FILE_WHEN_NOW, ahead_work, ahead_read, &ahead) == RV_OK)
        return 1;
    end_ahead();
    return 0;
}

static void load_wanted(void *arg)
{
    (void)arg;
    timer_armed = 0;
    load_and_build(0);
}

/* UI task. Reads the wanted outlines, then builds their characters once
 * Apple's glyph pass is done. */
static void load_and_build(int disk_runs)
{
    static int initialised;
    if (!initialised) {
        initialised = 1;
        emoji_mode(self, rv_setting_int_get(self, KEY_EMOJI));
    }
    want_ui_script();
    int rebuild = 0;
    /* The block of a read that ends here takes room of its own. */
    if (disk_runs || may_read()) {
        if (!disk_runs && reads_due() && read_ahead())
            return;
        held = 0;
        if (!read_wanted())
            hold();
    }
    for (int s = 0; s < SCRIPT_COUNT; s++) {
        /* A script that could not be read stays unwanted, for a later string. */
        if (!outlines_loaded(s))
            wanted[s] = 0;
        rebuild |= stale[s];
    }
    if (!rebuild) {
        if (unordered)
            show_text();
        return;
    }
    void *model = UI_GetSelectionModel();
    if (!model || !SelectionModel_GlyphsReady(model)) {
        arm(++polls <= READY_POLLS ? READY_POLL_MS : SLOW_POLL_MS);
        return;
    }
    polls = 0;
    append_glyphs();
    for (int s = 0; s < SCRIPT_COUNT; s++)
        stale[s] = 0;
    show_text();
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

/* The existing script scan also screens out ordinary labels before
 * entering the emoji parser. CESU-8 surrogates start with ED. */
static int observe(const char *text)
{
    int candidate = 0;
    if (!text)
        return 0;
    for (size_t i = 0; i < FIELD_BYTES && text[i]; i++) {
        unsigned lead = (unsigned char)text[i];
        if (lead < 0xc0)
            continue;
        if (lead == 0xe2 || lead == 0xed || lead >= 0xef)
            candidate = 1;
        if (lead >= 0xf0)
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
    return candidate;
}

/* Loads the module that orders right-to-left text once a text needed it. */
static void load_order(void)
{
    if (bidi_wanted() && !bidi_loaded() && may_read())
        arm(1);
}

struct marquee_draw {
    uint32_t graphics;
    int32_t bounds[4];
    struct emoji_line line;
};

static struct marquee_draw *rtl_marquee;
static struct marquee_draw *scrolling;

/* Firmware 2.0.5 TextView layout, from TextView_DrawTextLayout. */
enum {
    TextView_baseline_shift = 0xeb,
    LAYOUT_CENTER = 1 << 24,
    LAYOUT_CENTER_ASCENT = 1 << 25,
    LAYOUT_BOTTOM = 1 << 26,
    LAYOUT_WRAP = 1 << 27
};

/* The baseline Apple gives one line of text in `rect`, or EMOJI_CENTRE
 * for wrapped text. */
static int text_baseline(const uint8_t *view, void *graphics, const int32_t *rect)
{
    uint32_t flags = RV_FIELD(view, View_flags, uint32_t);
    if (flags & LAYOUT_WRAP)
        return EMOJI_CENTRE;
    int ascent = GraphicsContext_GetFontAscent(graphics);
    int descent = GraphicsContext_GetFontDescent(graphics);
    int height = rect[2] - rect[0], baseline;
    if (flags & LAYOUT_CENTER)
        baseline = rect[0] + (height - ascent - descent) / 2 + ascent;
    else if (flags & LAYOUT_CENTER_ASCENT)
        baseline = rect[0] + (height - ascent) / 2 + ascent;
    else if (flags & LAYOUT_BOTTOM)
        baseline = rect[2] - descent;
    else
        baseline = rect[0] + ascent;
    return baseline - (int8_t)view[TextView_baseline_shift];
}

/* The marquee draws each line into its cache with the TextView layout rules,
 * in the cache bounds. Each copy moves its rows to the destination. */
static uint32_t copy_line(uint32_t graphics, uint32_t cache, uint32_t source,
                          uint32_t destination, const void *next, uint32_t alpha,
                          uint32_t mode)
{
    uint32_t result =
        rv_hook_next(next, graphics, cache, source, destination, alpha, mode);
    if (scrolling && scrolling->graphics == graphics) {
        const int32_t *bounds =
            (const void *)(uintptr_t)(cache + MarqueeLine_cache_bounds -
                                      MarqueeLine_cache);
        const int32_t *from = (const void *)(uintptr_t)source;
        const int32_t *to = (const void *)(uintptr_t)destination;
        const uint8_t *view = (const void *)(uintptr_t)(graphics - TextView_context);
        int baseline = text_baseline(view, (void *)(uintptr_t)graphics, bounds);
        if (baseline != EMOJI_CENTRE)
            baseline += to[0] - from[0];
        struct emoji_marquee marquee = {from, bounds[3] - bounds[1],
                                        rtl_marquee != NULL};
        emoji_paint(&scrolling->line, (void *)(uintptr_t)graphics, to,
                    TextAlign_Left, baseline, &marquee);
    }
    return result;
}

/* Apple lays out the reordered string. Its renderer draws the shortened
 * string with the view's styling. */
static const char *fit_right(void *graphics, char *display, int width, int ellipsis)
{
    /* draw_text already measured the full string and found overflow. */
    if (ellipsis && GraphicsContext_MeasureUtf8(graphics, "…") > width)
        return "";

    size_t remaining = strlen(display);
    size_t prefix = ellipsis ? 3 : 0;
    char *start = display;
    do {
        size_t skipped = bidi_skip_cluster(start, remaining) - start;
        remaining -= skipped;
        start += skipped;
        /* draw_text reserves three bytes before the visual string. */
        display = start - prefix;
        if (prefix)
            memcpy(display, "…", prefix);
    } while (remaining && GraphicsContext_MeasureUtf8(graphics, display) > width);
    return display;
}

static uint32_t draw_text(uint32_t view, uint32_t text, uint32_t style,
                          const void *next)
{
    const char *logical = (const char *)(uintptr_t)text;
    int candidate = observe(logical);
    char visual[LINE_BYTES + 3];
    struct emoji_line line;
    int emoji = candidate && emoji_prepare(&line, logical, visual + 3, labels);
    uint8_t *native = (void *)(uintptr_t)view;
    void *graphics = native + TextView_context;
    int wraps = (RV_FIELD(native, View_flags, uint32_t) & LAYOUT_WRAP) != 0;
    if (wraps && !emoji) {
        /* The view keeps pointers into the text from one draw to the next. */
        wrapped_begin(graphics, logical);
        uint32_t drawn = rv_hook_next(next, view, text, style, 0, 0, 0);
        wrapped_end();
        load_order();
        return drawn;
    }
    const char *display =
        emoji ? line.text : label_visual(labels, logical, visual + 3, FIELD_BYTES);
    if (display == logical) {
        load_order();
        return rv_hook_next(next, view, text, style, 0, 0, 0);
    }

    int rtl = bidi_starts_rtl(logical, FIELD_BYTES);
    load_order();
    if (!emoji && !rtl)
        return rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);

    int32_t rect[4];
    View_GetLocalContentRect(native, rect);
    int width = rect[3] - rect[1];
    uint8_t alignment = native[TextView_align];
    if (rtl && width > 0) {
        View_BindGraphicsContext(native, graphics);
        if (GraphicsContext_MeasureUtf8(graphics, display) > width) {
            int ellipsis = alignment != TextAlign_Center && !rtl_marquee;
            display = fit_right(graphics, visual + 3, width, ellipsis);
            if (alignment != TextAlign_Center)
                native[TextView_align] = TextAlign_Right;
            if (emoji && *display) {
                unsigned kept = 0;
                for (unsigned i = 0; i < line.count; i++) {
                    char *mark = line.text + line.marks[i].offset;
                    if (mark < display + (ellipsis ? 3 : 0))
                        continue;
                    line.marks[kept] = line.marks[i];
                    line.marks[kept++].offset = mark - display;
                }
                line.count = kept;
                line.text = (char *)display;
            }
        }
    }
    /* `display` is on the stack: no draw may start from its line positions. */
    if (wraps)
        native[TextView_text_changed] = 1;
    uint32_t result = rv_hook_next(next, view, (uintptr_t)display, style, 0, 0, 0);
    if (wraps)
        native[TextView_text_changed] = 1;
    if (emoji && *display)
        emoji_paint(&line, graphics, rect, native[TextView_align],
                    text_baseline(native, graphics, rect), NULL);
    native[TextView_align] = alignment;
    return result;
}

/* MarqueeTextView_SetText keeps the logical string for change detection and
 * a string per line. Only the line's rasterizer needs visual order. */
static RV_ARM uint32_t set_marquee_text(uint32_t string, const void *next)
{
    uint32_t original = rv_hook_next(next, string, 0, 0, 0, 0, 0);
    int candidate = observe((const char *)(uintptr_t)original);
    char visual[LINE_BYTES];
    const char *logical = (const char *)(uintptr_t)original;
    struct emoji_line line;
    const char *display = candidate && emoji_prepare(&line, logical, visual, labels)
                              ? line.text
                              : bidi_visual(logical, visual, FIELD_BYTES);
    load_order();
    if (display == (const char *)(uintptr_t)original)
        return original;
    NativeString_AssignUtf8((void *)(uintptr_t)string, display);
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
    if (first < end && rows > 0 && rows <= MAX_MASK_ROWS && x >= 0 &&
        x + (end - first) <= from[3] && from[0] >= 0) {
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
            if (bits == 8 && format == BMapFormat_Mask8 && bounds[0] == 0 &&
                bounds[1] == 0 && from[2] <= bounds[2] &&
                x + (end - first) <= bounds[3] && stride >= bounds[3])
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
    uint32_t result =
        copy_line(graphics, cache, (uintptr_t)from, (uintptr_t)to, next, alpha, mode);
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
    int candidate = observe(logical);
    struct marquee_draw draw, *old = scrolling;
    draw.graphics = view + TextView_context;
    char visual[LINE_BYTES];
    scrolling =
        candidate && emoji_prepare(&draw.line, logical, visual, labels) ? &draw : NULL;
    struct marquee_draw *previous = rtl_marquee;
    rtl_marquee = NULL;

    if (bidi_rtl_length(logical, FIELD_BYTES) &&
        bidi_starts_rtl(logical, FIELD_BYTES)) {
        View_GetLocalContentRect(native, draw.bounds);
        rtl_marquee = &draw;
    }
    uint32_t result = rv_hook_next(next, view, text, style, 0, 0, 0);
    scrolling = old;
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
        return copy_line(graphics, cache, source, destination, next, alpha, mode);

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
        return copy_line(graphics, cache, source, destination, next, alpha, mode);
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
    return copy_faded(graphics, next, cache, from, to, rtl_marquee->bounds[1], alpha,
                      mode);
}

static int supports(const char *script)
{
    return script && script_named(script) >= 0;
}

static const struct scripts_service service = {supports};

static uint32_t list_property(uintptr_t model, uint32_t type, uint32_t property,
                              uint32_t row, const void *next, uintptr_t *out)
{
    uint32_t result = rv_hook_next(next, model, type, property, row, (uintptr_t)out, 0);
    if (result && type == Property_String && (int32_t)row >= 0)
        list_observe(self, (void *)model, property, row);
    return result;
}

static uint32_t list_destroy(uintptr_t model, const void *next)
{
    list_forget(self, (void *)model);
    return rv_hook_next(next, model, 0, 0, 0, 0, 0);
}

/* The package can be another one after disk mode. */
static uint32_t disk_mode_exit(const void *next)
{
    held = 0;
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_DiskModeExit_PopToMainScreen_call, disk_mode_exit),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_IndexedProperty_slot, list_property),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_Destroy_slot, list_destroy),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_Destroy_call, list_destroy),
    RV_HOOK_FILTER(RV_SITE_TextView_DrawString_entry, draw_text),
    RV_HOOK_FILTER(RV_SITE_Text_DrawLine_entry, wrapped_line),
    RV_HOOK_FILTER(RV_SITE_GraphicsContext_DrawUtf8Truncated_entry, wrapped_shortened),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_SetText_GetUtf8_call, set_marquee_text),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_slot, draw_marquee),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyVisibleRect_call, blit_marquee),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_CopyWrappedRect_call, blit_marquee),
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_BuildNormal_call, build_glyphs),
};

static const rv_text_id styles[] = {
    [EMOJI_COLOUR] = RV_TEXT(colour),
    [EMOJI_FLAT] = RV_TEXT(flat),
    [EMOJI_MONO] = RV_TEXT(monochrome),
    [EMOJI_OFF] = RV_TEXT_CORE(off),
};
static const rv_text_id captions[] = {
    [EMOJI_COLOUR] = RV_TEXT(full_colour),
    [EMOJI_FLAT] = RV_TEXT(flat_colour),
    [EMOJI_MONO] = RV_TEXT(text_colour),
    [EMOJI_OFF] = RV_TEXT(original),
};
static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_RTL, 0, 0),
    RV_SETTING_CHOICE(KEY_EMOJI, RV_TEXT(emoji), EMOJI_COLOUR, styles,
                      .captions = captions),
};
static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LANGUAGE,
                  RV_ROW_SETTING(RV_TEXT(emoji), KEY_EMOJI),
                  .pane = RV_PANE(.caption_setting = KEY_EMOJI,
                                  .bitmap = RV_BITMAP("settings-emoji")),
                  .host = "appearance", .host_screen = "appearance",
                  .host_after = "font"),
};

static void change_style(uint16_t key)
{
    if (key == KEY_RTL)
        return;
    list_forget(self, NULL);
    emoji_mode(self, rv_setting_int_get(self, KEY_EMOJI));
    rv_ui_redraw(self);
}

RV_DESCRIPTOR(descriptor, RV_HOOKS(hooks), RV_SETTINGS(settings), RV_ENTRIES(entries),
              .setting_changed = change_style, .service = &service);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    emoji_mode(self, EMOJI_OFF);
    /* The timer runs after boot. Seeing a supported script before the
     * chosen language is known arms it again. */
    arm(1);
    return &descriptor;
}
