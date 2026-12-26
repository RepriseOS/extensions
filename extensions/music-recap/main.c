/* SPDX-License-Identifier: GPL-3.0-only */
#include "rv_canvas.h"
#include "rv_ui.h"

#include "frames.h"
#include "wheel.h"

#include "recap.h"
#include "player.h"

static struct recap *book;
static struct library library;
static struct recap_date today;
static struct rv_timer *calendar, *music;
static uint64_t playing;
static const char *error;

enum { FADE_US = 210000 };

static int count;
static rv_extension_handle self;
static struct rv_timer *loading, *fade, *scroll;
static unsigned char *current;
static uint16_t *pixels;
static struct run *cache[MAX_PAGES];
static int page, previous, prepared, offset, ticker_width;
static uint32_t started;
static int frame_pending;
static unsigned bitmap_weight;
static struct wheel_state wheel;
static char ticker[384];

static int measure(void *gc, const char *text, int size, int bold)
{
    uint32_t font[2];
    Font_Construct(font, "Helvetica", size, bold);
    /* Custom sizes need their own glyphs before the first measurement. */
    void *face = (void *)(font[0] & ~1u);
    if (face && RV_METHOD(face, Font_uses_glyph_set_method, int (*)(void *))(face) &&
        RV_METHOD(face, Font_open_method, int (*)(void *))(face)) {
        void *set = RV_METHOD(face, Font_glyph_set_method, void *(*)(void *))(face);
        if (set) {
            uint32_t built = 0;
            BitSet_AddUtf8(set, text);
            RV_METHOD(face, Font_build_glyphs_method,
                      int (*)(void *, uint32_t, uint32_t *))(
                face, GlyphStrikeKind_Append, &built);
        }
    }
    GraphicsContext_SetFont(gc, font);
    int w = GraphicsContext_MeasureUtf8(gc, text);
    if (w <= 0) {
        Font_Construct(font, "Helvetica", 58, FontStyle_Bold);
        GraphicsContext_SetFont(gc, font);
        w = GraphicsContext_MeasureUtf8(gc, text);
    }
    return w;
}

static int fit(void *gc, const char *text, int x, int baseline, int size, int bold,
               int limit, int *heading_shift)
{
    int w = measure(gc, text, size, bold);
    if (w > limit && size == 68 && !bold)
        w = measure(gc, text, 58, 0);
    while (w > limit && size > 100) {
        size = size > 150 ? 144 : 96;
        w = measure(gc, text, size, bold);
        if (heading_shift)
            *heading_shift = size == 144 ? 10 : 14;
    }
    if (heading_shift && *heading_shift)
        baseline -= size == 144 ? 4 : 6;

    char short_text[NAME_BYTES + 4];
    if (w > limit && *text) {
        int n = rv_copy_utf8(short_text, NAME_BYTES, text);
        while (n && w > limit) {
            do {
                --n;
            } while (n && (short_text[n] & 192) == 128);
            memcpy(short_text + n, "...", 4);
            w = GraphicsContext_MeasureUtf8(gc, short_text);
        }
        text = short_text;
    }
    if (x == 0)
        x = 166 - w / 2;
    else if (x < 0)
        x = -x - w;
    GraphicsContext_SetTextPen(gc, x, baseline);
    GraphicsContext_DrawUtf8(gc, text);
    return w;
}

static void label(void *gc, const char *text, int x, int baseline, int size, int bold)
{
    if (*text)
        fit(gc, text, x, baseline, size, bold, 276, NULL);
}

static void sparkle(uint16_t *pixels, int x, int y, int radius)
{
    for (int dy = -radius; dy <= radius; dy++) {
        int distance = dy < 0 ? -dy : dy;
        int span = 256 * radius * (radius - distance) / (radius + 2 * distance);
        int half = span >> 8;
        uint16_t *row = pixels + (y + dy) * WIDTH;
        for (int dx = -half; dx <= half; dx++)
            row[x + dx] = 0xffff;
        int edge = span & 255;
        uint16_t shade = (edge >> 3) * 0x801 + (edge >> 2) * 0x20;
        if (edge > 32) {
            row[x - half - 1] = shade;
            row[x + half + 1] = shade;
        }
    }
}

static void compose(int index)
{
    const struct story *s = book->pages + index;
    paint_lights(pixels, s->theme);
    uint32_t bmp[Bitmap_bytes / 4], gc[GraphicsContext_bytes / 4];
    Bitmap_Construct(bmp);
    GraphicsContext_InitFromBitmapResource(gc, bmp, current);
    static const uint8_t white[] = {255, 255, 255, 255};
    GraphicsContext_SetColor(gc, white);
    GraphicsContext_SetDrawMode(gc, GraphicsDrawMode_Text);
    GraphicsContext_SetOrigin(gc, 0, 10);
    if (s->size) {
        int baseline = 137 - (320 - (int)s->size) / 13;
        int heading_shift = 0;
        fit(gc, s->headline, 0, baseline, s->size, 1, 276,
            s->song_title ? &heading_shift : NULL);
        label(gc, s->heading, 0, 63 + heading_shift, 55, 1);
        label(gc, s->line1, 0, 169, 68, 0);
        if (*s->line2)
            label(gc, s->line2, 0, 190, 68, 0);
        if (s->stars) {
            sparkle(pixels, 59, 139, 9);
            sparkle(pixels, 274, 94, 13);
        }
    } else {
        label(gc, s->heading, 0, 53, 55, 1);
        for (int i = 0; i < 5 && *book->counts[i]; ++i) {
            int w = fit(gc, book->counts[i], -284, 82 + i * 28, 61, 0, 124, NULL);
            fit(gc, book->names[i], 48, 82 + i * 28, 72, 1, 226 - w, NULL);
            if (i < 4 && *book->counts[i + 1]) {
                for (int x = 48; x < 284; ++x) {
                    uint16_t *p = pixels + (100 + i * 28) * WIDTH + x;
                    *p = ((*p >> 1) & 0x7bef) + 0x2104;
                }
            }
        }
    }
    GraphicsContext_Destroy(gc);
    Bitmap_Destroy(bmp);
    for (int i = 0; i < count; ++i) {
        int r = i == index ? 4 : 2;
        int y = 132 + (2 * i + 1 - count) * 8;
        for (int row = -r; row <= r; ++row) {
            for (int dx = -r; dx <= r; ++dx) {
                if (dx * dx + row * row > r * r + 1)
                    continue;
                uint16_t *p = pixels + (y + row) * WIDTH + 14 + dx;
                unsigned v = (*p | (unsigned)*p << 16) & 0x07e0f81f;
                v = ((v * 19 + 0x07e0f81f * 13) >> 5) & 0x07e0f81f;
                *p = i == index ? 0xffff : (v | v >> 16);
            }
        }
    }
}

static void advance_ticker(void *arg)
{
    (void)arg;
    if (++offset >= ticker_width + 36) {
        offset = -48;
        rv_ui_invalidate(self, &(struct rv_rect){0, 0, WIDTH, 30});
        return;
    }
    if (offset >= 0)
        rv_ui_invalidate(self, &(struct rv_rect){0, 0, WIDTH, 30});
}

static int read_wheel(int busy)
{
    uint32_t motion = *(volatile uint32_t *)(ADDR_WheelState + WheelState_position);
    uint32_t contact = *(volatile uint32_t *)(ADDR_WheelState + WheelState_touch_count);
    return wheel_turn(&wheel, motion, contact, Clock_GetMicroseconds(), busy);
}

static void animate(void *arg)
{
    (void)arg;
    if (!frame_pending) {
        frame_pending = 1;
        rv_ui_invalidate(self, NULL);
    }
}

/* A busy UI can coalesce invalidations. Only blend frames it actually draws. */
static unsigned transition_weight(void)
{
    frame_pending = 0;
    uint32_t elapsed = Clock_GetMicroseconds() - started;
    unsigned weight = 32;
    if (elapsed < FADE_US) {
        weight = 2 + elapsed * 30 / FADE_US;
    } else {
        rv_timer_cancel(self, &fade);
        read_wheel(1);
    }
    return weight;
}

static void *body, *strip;

/* Bind only during a draw. A partial clip, shifted view or unfamiliar
 * backing store must use the firmware blitter. */
static int present(const struct run *from, unsigned weight)
{
    const struct rv_rect *clip = rv_gfx_clip();
    if (!body || clip->width != WIDTH || clip->height != HEIGHT)
        return 0;

    uint32_t gc[GraphicsContext_bytes / 4];
    GraphicsContext_ConstructDefault(gc);
    View_BindGraphicsContext(body, gc);
    const uint8_t *bitmap = RV_FIELD(gc, GraphicsContext_bitmap, const uint8_t *);
    const int32_t *bounds = bitmap ? (const int32_t *)(bitmap + Bitmap_bounds) : NULL;
    const int32_t *area = (const int32_t *)((uint8_t *)gc + GraphicsContext_clip_top);
    int copied = 0;
    if (bounds && !bounds[0] && !bounds[1] && bounds[2] == HEIGHT &&
        bounds[3] == WIDTH && !area[0] && !area[1] && area[2] == HEIGHT &&
        area[3] == WIDTH && !RV_FIELD(gc, GraphicsContext_origin_x, int) &&
        !RV_FIELD(gc, GraphicsContext_origin_y, int)) {
        uint32_t *dest = RV_FIELD(bitmap, Bitmap_pixels, uint32_t *);
        unsigned stride = RV_FIELD(bitmap, Bitmap_stride, unsigned);
        unsigned format = RV_FIELD(bitmap, Bitmap_format, uint16_t);
        if (dest && !((uintptr_t)dest & 3) && stride == WIDTH * 4 &&
            format == BMapFormat_BGRA8888) {
            render_canvas(dest, from, cache[page], weight);
            copied = 1;
        }
    }
    GraphicsContext_Destroy(gc);
    return copied;
}

static void draw(const struct rv_context *ctx, int w, int h)
{
    (void)ctx;
    if (page < 0 || !current) {
        struct rv_rect bounds = {0, 0, w, h};
        rv_gfx_fill(&bounds, 0xff000000);
        if (error) {
            bounds.y -= 13;
            rv_gfx_text_in(&bounds, RV_FONT_LARGE, 0xffffffff, error, RV_ALIGN_CENTER);
            bounds.y += 28;
            rv_gfx_text_in(&bounds, RV_FONT_TEXT, 0xffffffff,
                           library.error && *library.detail
                               ? "Try opening Music Recap again."
                               : "Try again after restarting.",
                           RV_ALIGN_CENTER);
        } else {
            rv_gfx_text_in(&bounds, RV_FONT_LARGE, 0xffffffff, "Loading...",
                           RV_ALIGN_CENTER);
        }
        return;
    }
    unsigned weight = fade ? transition_weight() : 32;
    const struct run *from = fade ? cache[previous] : NULL;
    if (!cache[page] || !present(from, weight)) {
        if (cache[page] && weight != bitmap_weight) {
            render(pixels, from, cache[page], weight);
            bitmap_weight = weight;
        }
        const struct rv_rect *clip = rv_gfx_clip();
        rv_gfx_bmap_rows(0, 0, current, clip->y + clip->height, 0);
    }
    if (!*ticker)
        return;
    if (!ticker_width) {
        ticker_width = rv_gfx_measure(RV_FONT_TITLE, ticker);
        if (ticker_width > 300) {
            offset = -48;
            scroll = rv_timer_start(self, 40, 1, advance_ticker, NULL);
        }
    }
    int x = (w - ticker_width) / 2;
    if (ticker_width > 300)
        x = 10 - (offset > 0 ? offset : 0);
    rv_gfx_text(x, 9, RV_FONT_TITLE, 0xffffffff, ticker);
    if (ticker_width > 300 && x + ticker_width + 36 < w)
        rv_gfx_text(x + ticker_width + 36, 9, RV_FONT_TITLE, 0xffffffff, ticker);
}

static void soundtrack(void *arg)
{
    (void)arg;
    music = NULL;
    uint64_t id = book->pages[page].dbid;
    void *player = rv_player_lock();
    if (id != playing) {
        if (playing && current_song(player, playing, NULL, 0))
            MediaPlayer_Stop(player);
        playing = id && queue_song(player, id) ? id : 0;
    }
    if (playing && !MediaPlayer_IsStopped(player) &&
        current_song(player, playing, *ticker ? NULL : ticker, sizeof ticker)) {
        music = rv_timer_start(self, 500, 0, soundtrack, NULL);
    } else {
        playing = 0;
        *ticker = 0;
        rv_timer_cancel(self, &scroll);
    }
    rv_player_unlock(player);
    if (!ticker_width || !playing)
        rv_ui_invalidate(self, &(struct rv_rect){0, 0, WIDTH, 30});
}

static void show(int target)
{
    if (!current || target < 0 || target >= count || target == page)
        return;
    rv_timer_cancel(self, &fade);
    rv_timer_cancel(self, &scroll);
    read_wheel(1);
    previous = page;
    page = target;
    rv_timer_cancel(self, &music);
    *ticker = 0;
    /* Rapid turns should not start a disk read for each intermediate page. */
    music = rv_timer_start(self, previous < 0 ? 10 : FADE_US / 1000 + 30, 0, soundtrack,
                           NULL);
    ticker_width = 0;
    offset = 0;

    if (previous >= 0 && cache[previous] && cache[page]) {
        started = Clock_GetMicroseconds();
        fade = rv_timer_start(self, 20, 1, animate, NULL);
    }
    bitmap_weight = 0;
    frame_pending = 1;
    if (!cache[page])
        compose(page);
    rv_ui_invalidate(self, NULL);
}

static void clear_cache(void)
{
    while (prepared > 0) {
        --prepared;
        rv_free(self, cache[prepared]);
        cache[prepared] = NULL;
    }
}

/* Yield to the UI between pages. If the heap is tight, uncached pages
 * still work with a direct cut and the single display bitmap. */
static void prepare(void *arg)
{
    (void)arg;
    loading = NULL;
    if (prepared < count && rv_heap_free_bytes() > 512 * 1024) {
        compose(prepared);
        unsigned bytes = pack(pixels, NULL) * sizeof(struct run);
        struct run *runs = rv_alloc(self, bytes);
        if (runs) {
            pack(pixels, runs);
            cache[prepared++] = runs;
            if (prepared < count)
                loading = rv_timer_start(self, 10, 0, prepare, NULL);
        }
    }
    if (!loading)
        show(0);
}

void *scan_alloc(unsigned bytes)
{
    if (rv_heap_free_bytes() < bytes + 128 * 1024)
        return NULL;
    return rv_alloc(self, bytes);
}

void scan_free(void *ptr)
{
    rv_free(self, ptr);
}

static void load(void *arg)
{
    (void)arg;
    loading = NULL;
    enum scan_result result = scan_step(&library, book, today);
    if (result == SCAN_READY) {
        count = book->count;
        prepare(NULL);
        return;
    }
    if (result == SCAN_FAILED) {
        error = library.error;
    } else {
        loading = rv_timer_start(self, result == SCAN_RETRY ? 150 : 10, 0, load, NULL);
        if (loading)
            return;
        scan_close(&library);
        library.detail[0] = 0;
        error = "Couldn't schedule library scan.";
    }
    rv_ui_invalidate(self, NULL);
}

/* 2.0.5 reveal canvases have a second layout containing only the canvas.
 * Its instance list is private to this screen. Keep the two shared views'
 * original frames so another extension gets the standard 220 px canvas. */
static int32_t body_edges[12], strip_edges[12];

static void fill_screen(const struct rv_context *ctx)
{
    void *manager = UI_GetLayoutManager();
    uint32_t layout = RV_FIELD(manager, LayoutManager_layout, uint32_t);
    if ((layout >> 24) != 0x71)
        return;

    uint32_t bytes = 0;
    uint32_t bare = layout + 9;
    uint32_t *list =
        ResourceBank_GetResource(UI_GetResourceBank(), Resource_SSin, bare + 1, &bytes);
    if (!list || bytes < 32 || list[0] != 1 || list[1] != 20)
        return;
    uint32_t id = list[3 + SsinInstance_template / 4];
    if ((id >> 24) != 0x71)
        return;
    void *owner = RV_FIELD(manager, LayoutManager_template_owner, void *);
    void *box = owner ? UI_FindTemplateView(owner, id) : NULL;
    if (!box)
        return;
    void *canvas = View_FindViewById(box, id + 1);
    void *band = View_FindViewById(box, id + 2);
    if (!canvas || !band || RV_FIELD(canvas, View_property, uint32_t) != layout + 7)
        return;

    body = canvas;
    strip = band;
    memcpy(body_edges, (uint8_t *)body + View_constraints, sizeof body_edges);
    memcpy(strip_edges, (uint8_t *)strip + View_constraints, sizeof strip_edges);
    RV_METHOD(ctx->controller, ScreenController_switch_layout_method,
              void (*)(void *, uint32_t, uint32_t, uint32_t))(ctx->controller, bare, 0,
                                                              0);
    /* Each edge is a reference, a mode and the pixel offset. */
    int32_t edges[12];
    memcpy(edges, body_edges, sizeof edges);
    edges[2] = 0;
    View_SetEdgeConstraints(body, edges, 1);
    memcpy(edges, strip_edges, sizeof edges);
    edges[8] = 0;
    View_SetEdgeConstraints(strip, edges, 1);
    View_UpdatePendingBounds(body);
    View_UpdatePendingBounds(strip);
}

static void restore_canvas(void)
{
    if (!body)
        return;
    View_SetEdgeConstraints(body, body_edges, 1);
    View_SetEdgeConstraints(strip, strip_edges, 1);
    body = strip = NULL;
}

static void opened(const struct rv_context *ctx)
{
    (void)ctx;
    page = -1;
    count = 0;
    error = NULL;
    memset(&library, 0, sizeof library);
    MediaPlayer_Stop(MediaPlayer_GetInstance());
    book = rv_alloc(self, sizeof *book);
    current = rv_alloc(self, RV_CANVAS_BMAP_BYTES(WIDTH, HEIGHT));
    if (current)
        pixels = rv_canvas_bmap(current, WIDTH, HEIGHT);
}

static void settled(const struct rv_context *ctx)
{
    fill_screen(ctx);
    if (book && current)
        loading = rv_timer_start(self, 100, 0, load, NULL);
    if (!loading)
        error = "Not enough memory.";
    rv_ui_invalidate(self, NULL);
}

static void closed(const struct rv_context *ctx)
{
    (void)ctx;
    restore_canvas();
    rv_timer_cancel(self, &loading);
    rv_timer_cancel(self, &fade);
    rv_timer_cancel(self, &scroll);
    rv_timer_cancel(self, &music);
    if (playing) {
        void *player = rv_player_lock();
        if (current_song(player, playing, NULL, 0))
            MediaPlayer_Stop(player);
        rv_player_unlock(player);
        playing = 0;
    }
    scan_close(&library);
    clear_cache();
    rv_free(self, book);
    book = NULL;
    rv_free(self, current);
    current = NULL;
    pixels = NULL;
}

static int input(const struct rv_context *ctx, const struct rv_input *in)
{
    (void)ctx;
    if (page < 0)
        return 0;
    if (in->kind == RV_INPUT_WHEEL) {
        int step = read_wheel(fade != NULL);
        if (step)
            show(page + step);
        return 1;
    }
    if (in->button != RV_BUTTON_CENTER && in->button != RV_BUTTON_NEXT &&
        in->button != RV_BUTTON_PREVIOUS)
        return 0;
    if (in->kind == RV_INPUT_RELEASE) {
        if (in->button == RV_BUTTON_CENTER && page == count - 1)
            rv_ui_pop(self);
        else
            show(page + (in->button == RV_BUTTON_PREVIOUS ? -1 : 1));
    }
    return 1;
}

enum { DECEMBER = 1 };
static const struct rv_setting settings[] = {RV_SETTING_BOOL(DECEMBER, 0, 0)};

static void refresh_date(void *arg)
{
    (void)arg;
    uint8_t date[DateTime_bytes] __attribute__((aligned(4))) = {0};
    RTC_ReadDateTime((struct DateTime *)date);
    today.year = RV_FIELD(date, DateTime_year, uint16_t);
    today.month = date[DateTime_month];
    today.day = date[DateTime_day];
    if (rv_setting_get_int(self, DECEMBER) != (today.month == 12))
        rv_setting_set_int(self, DECEMBER, today.month == 12);
}

static void changed(uint16_t key)
{
    refresh_date(NULL);
    if (key == RV_SETTING_KEY_ALL && !calendar) {
        calendar = rv_timer_start(self, 60000, 1, refresh_date, NULL);
        /* The first clock read can precede the end of startup. */
        rv_timer_start(self, 1000, 0, refresh_date, NULL);
    }
}

static void enter(const struct rv_context *ctx)
{
    (void)ctx;
    refresh_date(NULL);
    if (today.month == 12)
        rv_ui_push(self, "recap", NULL);
}

static void unload(void)
{
    rv_timer_cancel(self, &calendar);
    closed(NULL);
}

static const struct rv_screen screens[] = {
    RV_SCREEN_CANVAS("recap", RV_TEXT_MANIFEST_NAME, draw, input,
                     .transition = RV_TRANSITION_REVEAL, .opened = opened,
                     .settled = settled, .closed = closed),
};
static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_MAIN, 0, RV_ROW_ACTION(RV_TEXT_MANIFEST_NAME, enter),
                  .shown_by = DECEMBER, .preview = RV_PREVIEW_MUSIC),
};
static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
    .setting_changed = changed,
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    library.self = handle;
    return &descriptor;
}
