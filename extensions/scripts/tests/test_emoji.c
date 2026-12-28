/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Host pointers are wider than Apple's 32-bit slots. Place the two
 * pointers in unused, naturally aligned fields of the mock objects. */
#include "osos-2.0.5.h"
#undef Bitmap_pixels
#define Bitmap_pixels 80
#undef GraphicsContext_bitmap
#define GraphicsContext_bitmap 80
#include "emoji.c"
#include "list_preload.c"

static unsigned reads, redraws, live, peak, bytes_read;
static int fail_timer;
static int fail_read, fail_alloc;
static const char *root;
static int asleep, fail_async;
static uint32_t now;

/* The one work of rv_file_async. */
static struct {
    int (*work)(void *);
    void (*done)(void *, int);
    void *arg;
} async;
static int on_worker;
static unsigned ui_reads; /* of `reads`, those on the UI task */

void *bidi_allocate(size_t size)
{
    return malloc(size);
}

void bidi_free(void *block)
{
    free(block);
}

void *(rv_alloc)(rv_extension_handle owner, uint32_t size)
{
    if (fail_alloc)
        return NULL;
    size_t *block = malloc(sizeof *block + size);
    assert(block);
    *block = size;
    live += size;
    if (live > peak)
        peak = live;
    return block + 1;
}

void(rv_free)(rv_extension_handle owner, void *p)
{
    size_t *block = (size_t *)p - 1;
    live -= *block;
    free(block);
}

void(rv_ui_redraw)(rv_extension_handle owner)
{
    redraws++;
}

static struct rv_timer *test_timer_start(rv_extension_handle owner, uint32_t ms,
                                         int repeat, void (*fn)(void *), void *arg)
{
    assert((fn == fill || fn == list_batch) && !repeat);
    return fail_timer ? NULL : fn == fill ? (void *)&reads : (void *)&redraws;
}

struct rv_timer *rv_timer_start(rv_extension_handle s, uint32_t ms,
                                void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 0, callback, arg);
}

struct rv_timer *rv_timer_repeat(rv_extension_handle s, uint32_t ms,
                                 void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 1, callback, arg);
}

static void test_timer_stop(rv_extension_handle owner, struct rv_timer *t)
{
    assert(t == timer || t == preload.timer);
}

void rv_timer_stop(rv_extension_handle s, struct rv_timer **timer)
{
    if (*timer)
        test_timer_stop(s, *timer);
    *timer = NULL;
}

int(rv_file_open)(rv_extension_handle owner, const char *name, enum rv_file_mode mode,
                  struct rv_file **file)
{
    char path[1024];
    assert(mode == RV_FILE_READ && !strncmp(name, "asset:", 6));
    snprintf(path, sizeof path, "%s/%s.bin", root, name + 6);
    *file = (void *)fopen(path, "rb");
    assert(*file);
    return RV_OK;
}

int(rv_file_seek)(rv_extension_handle owner, struct rv_file *file, uint32_t offset)
{
    return fseek((FILE *)file, offset, SEEK_SET) ? RV_NOT_FOUND : RV_OK;
}

int(rv_file_read)(rv_extension_handle owner, struct rv_file *file, void *out,
                  uint32_t size, uint32_t *got)
{
    reads++;
    ui_reads += !on_worker;
    bytes_read += size;
    *got = fread(out, 1, size, (FILE *)file);
    return fail_read ? RV_NOT_FOUND : RV_OK;
}

int Disk_GetPowerState(uint32_t *powered)
{
    *powered = !asleep;
    return 0;
}

uint32_t Clock_GetMicroseconds(void)
{
    return now;
}

int(rv_file_async)(rv_extension_handle owner, enum rv_file_when when, int (*work)(void *),
                   void (*done)(void *, int), void *arg)
{
    assert(when == RV_FILE_WHEN_NOW && !async.done && arg);
    if (fail_async)
        return RV_NO_MEMORY;
    async.work = work;
    async.done = done;
    async.arg = arg;
    return RV_OK;
}

void(rv_file_async_cancel)(rv_extension_handle owner, const void *arg)
{
    if (async.arg == arg)
        async.done = NULL;
}

/* The work, or its failure with `result`. */
static void deliver(int result)
{
    void (*done)(void *, int) = async.done;
    assert(done);
    on_worker = 1;
    if (result == RV_OK)
        result = async.work(async.arg);
    on_worker = 0;
    async.done = NULL;
    done(async.arg, result);
}

void(rv_file_close)(rv_extension_handle owner, struct rv_file *file)
{
    if (!file)
        return;
    assert(!async.done); /* the work goes before its file */
    fclose((FILE *)file);
}

int GraphicsContext_MeasureUtf8(void *gc, const char *str)
{
    return strlen(str) * 5;
}

int GraphicsContext_GetFontAscent(void *gc)
{
    return 12;
}

static struct emoji_line line;
static char visual[LINE_BYTES];

static int prepare(const char *text)
{
    unsigned before = reads;
    int result = emoji_prepare(&line, text, visual, NULL);
    assert(before == reads);
    return result;
}

static void cold(const char *text, unsigned count)
{
    assert(prepare(text) && timer);
    fill(NULL);
    assert(prepare(text) && !timer && line.count == count);
    for (unsigned i = 0; i < count; ++i)
        assert(line.marks[i].tile->state == READY);
}

static void paint_test(void)
{
    uint64_t context[32] = {0}, bitmap[32] = {0};
    uint8_t *gc = (void *)context;
    uint8_t pixels[20][20][4] = {0};
    int32_t bounds[] = {0, 0, 20, 20}, clip[] = {4, 3, 16, 13};
    RV_FIELD(gc, GraphicsContext_bitmap, uint8_t *) = (void *)bitmap;
    RV_FIELD(bitmap, Bitmap_pixels, uint8_t *) = (void *)pixels;
    RV_FIELD(bitmap, Bitmap_stride, int) = sizeof pixels[0];
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888;
    memcpy((uint8_t *)bitmap + Bitmap_bounds, bounds, sizeof bounds);
    memcpy(gc + GraphicsContext_clip_top, clip, sizeof clip);
    gc[GraphicsContext_color] = 45;
    gc[GraphicsContext_color + 1] = 124;
    gc[GraphicsContext_color + 2] = 208;
    unsigned before = reads;
    assert(prepare("😀"));
    emoji_paint(&line, gc, bounds, TextAlign_Left, EMOJI_CENTRE, NULL);
    unsigned coverage = 0;
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++) {
            const uint8_t *p = pixels[y][x];
            if (!p[3])
                continue;
            assert(y >= 4 && y < 16 && x >= 3 && x < 13);
            if (style == EMOJI_MONO)
                assert(p[0] == 208 && p[1] == 124 && p[2] == 45);
            coverage++;
        }
    assert(coverage);

    /* Above a baseline at row 15, capitals under an ascent of 12 fill rows 4
     * to 14. The tile has its middle on theirs, rows 0 to 18. */
    int32_t open[] = {0, 0, 20, 20};
    memcpy(gc + GraphicsContext_clip_top, open, sizeof open);
    memset(pixels, 0, sizeof pixels);
    emoji_paint(&line, gc, bounds, TextAlign_Left, 15, NULL);
    int low = 20, high = -1;
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++)
            if (pixels[y][x][3]) {
                low = y < low ? y : low;
                high = y > high ? y : high;
            }
    const uint8_t *mask =
        (const uint8_t *)line.marks[0].tile->pixels + (style == EMOJI_MONO ? 0 : RGB);
    int first = 0, last = MASK - 1;
    while (!mask[first])
        first++;
    while (!mask[last])
        last--;
    assert(low == first / SIDE && high == last / SIDE);

    /* Near an edge of its box the tile moves inside. */
    for (int baseline = 10; baseline <= 20; baseline += 10) {
        memset(pixels, 0, sizeof pixels);
        emoji_paint(&line, gc, bounds, TextAlign_Left, baseline, NULL);
        int start = baseline == 10 ? 0 : 1;
        for (int k = 0; k < MASK; k++)
            assert(pixels[start + k / SIDE][k % SIDE][3] == mask[k]);
    }

    /* A 12 pixel line averages the tile: its coverage stays close to the
     * 19 pixel tile's, scaled by area. */
    unsigned native = 0, small = 0;
    for (int k = 0; k < MASK; k++)
        native += mask[k];
    memset(pixels, 0, sizeof pixels);
    int32_t narrow[] = {0, 0, 12, 20};
    emoji_paint(&line, gc, narrow, TextAlign_Left, EMOJI_CENTRE, NULL);
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++)
            small += pixels[y][x][3];
    assert(small * MASK > native * 144 * 9 / 10 &&
           small * MASK < native * 144 * 11 / 10);
    memcpy(gc + GraphicsContext_clip_top, clip, sizeof clip);

    memset(pixels, 255, sizeof pixels);
    for (int h = 1; h <= 20; h++) {
        bounds[2] = h;
        RV_FIELD(gc, GraphicsContext_origin_x, int) = h - 10;
        struct emoji_marquee marquee = {bounds, 15, h & 1};
        emoji_paint(&line, gc, bounds, TextAlign_Center, EMOJI_CENTRE, &marquee);
    }
    assert(before == reads);
}

/* A tile on its way shows three dots in the text colour. */
static void placeholder_test(void)
{
    uint64_t context[32] = {0}, bitmap[32] = {0};
    uint8_t *gc = (void *)context;
    uint8_t pixels[20][20][4] = {0}, empty[20][20][4] = {0};
    int32_t bounds[] = {0, 0, 20, 20}, clip[] = {0, 0, 20, 20};
    int32_t narrow[] = {0, 0, 12, 20};
    RV_FIELD(gc, GraphicsContext_bitmap, uint8_t *) = (void *)bitmap;
    RV_FIELD(bitmap, Bitmap_pixels, uint8_t *) = (void *)pixels;
    RV_FIELD(bitmap, Bitmap_stride, int) = sizeof pixels[0];
    RV_FIELD(bitmap, Bitmap_format, uint16_t) = BMapFormat_BGRA8888;
    memcpy((uint8_t *)bitmap + Bitmap_bounds, bounds, sizeof bounds);
    memcpy(gc + GraphicsContext_clip_top, clip, sizeof clip);
    gc[GraphicsContext_color] = 45;
    gc[GraphicsContext_color + 1] = 124;
    gc[GraphicsContext_color + 2] = 208;
    emoji_mode(NULL, style);
    assert(prepare("😀") && timer && line.marks[0].tile->state == PENDING);
    unsigned before = reads, held = live;

    /* The tile starts at row 1. The dots have their middle on its row 9. */
    emoji_paint(&line, gc, bounds, TextAlign_Left, EMOJI_CENTRE, NULL);
    unsigned total = 0;
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++) {
            const uint8_t *p = pixels[y][x];
            if (!p[3])
                continue;
            assert(y >= 9 && y <= 11 && p[3] <= 76);
            assert(p[0] == 208 && p[1] == 124 && p[2] == 45);
            total += p[3];
        }
    assert(pixels[10][4][3] == 76 && pixels[10][9][3] == 76 && pixels[10][14][3] == 76);

    /* Smaller text averages the dots. */
    memset(pixels, 0, sizeof pixels);
    emoji_paint(&line, gc, narrow, TextAlign_Left, EMOJI_CENTRE, NULL);
    unsigned small = 0;
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++)
            small += pixels[y][x][3];
    assert(small * MASK > total * 144 * 9 / 10 && small * MASK < total * 144 * 11 / 10);

    /* The clip and the fade of a scrolling line hold. */
    clip[1] = 6;
    memcpy(gc + GraphicsContext_clip_top, clip, sizeof clip);
    memset(pixels, 0, sizeof pixels);
    int32_t edge[] = {0, 0, 20, 14};
    struct emoji_marquee marquee = {edge, 15, 0};
    emoji_paint(&line, gc, edge, TextAlign_Left, EMOJI_CENTRE, &marquee);
    assert(!pixels[10][4][3] && pixels[10][9][3] == 76 * 220 >> 8);
    assert(pixels[10][13][3] == 72 * 73 >> 8);
    assert(before == reads && held == live);
    clip[1] = 0;
    memcpy(gc + GraphicsContext_clip_top, clip, sizeof clip);

    /* The loaded tile has no dots, and a failed one paints nothing. */
    fill(NULL);
    assert(prepare("😀") && line.marks[0].tile->state == READY);
    memset(pixels, 0, sizeof pixels);
    emoji_paint(&line, gc, bounds, TextAlign_Left, EMOJI_CENTRE, NULL);
    const uint8_t *mask =
        (const uint8_t *)line.marks[0].tile->pixels + (style == EMOJI_MONO ? 0 : RGB);
    for (int k = 0; k < MASK; k++)
        assert(pixels[1 + k / SIDE][k % SIDE][3] == mask[k]);
    emoji_mode(NULL, style);
    assert(prepare("😀"));
    fail_read = 1;
    fill(NULL);
    fail_read = 0;
    assert(line.marks[0].tile->state == MISSING);
    memset(pixels, 0, sizeof pixels);
    emoji_paint(&line, gc, bounds, TextAlign_Left, EMOJI_CENTRE, NULL);
    assert(!memcmp(pixels, empty, sizeof pixels));
}

/* Every smaller side reads inside the tile with weights of 256. A uniform
 * tile keeps its colour and an opaque tile its opacity. Colour under zero
 * coverage stays out of the average. */
static void filter_test(void)
{
    uint16_t tile[MASK + MASK / 2 + 1];
    uint8_t *mask = (uint8_t *)tile + RGB;
    for (int side = 1; side < SIDE; side++) {
        struct taps taps;
        area_taps(&taps, side);
        for (int i = 0; i < side; i++) {
            unsigned sum = 0;
            for (int k = 0; k < 3; k++) {
                sum += taps.weight[i][k];
                assert(!taps.weight[i][k] || taps.first[i] + k < SIDE);
            }
            assert(sum == 256);
        }
        for (int k = 0; k < MASK; k++) {
            tile[k] = 0x7bef;
            mask[k] = 255;
        }
        for (int row = 0; row < side; row++)
            for (int col = 0; col < side; col++) {
                unsigned rgb = 0;
                assert(sample(tile, mask, 1, &taps, row, col, &rgb) == 255);
                assert(rgb == 0x7bef);
            }
        for (int k = 0; k < MASK; k++) {
            int odd = (k % SIDE + k / SIDE) & 1;
            tile[k] = odd ? 0xffff : 0xf800;
            mask[k] = odd ? 0 : 128;
        }
        for (int row = 0; row < side; row++)
            for (int col = 0; col < side; col++) {
                unsigned rgb = 0;
                if (sample(tile, mask, 1, &taps, row, col, &rgb))
                    assert(rgb == 0xf800);
            }
    }
}

static unsigned rows, fields;

static int list_count(void *model, uint32_t type, uint32_t prop, uintptr_t *out)
{
    assert(type == Property_Count && prop == SongTitle);
    *out = rows;
    return 1;
}

int MediaListSelection_GetIndexedProperty(void *model, uint32_t type, uint32_t prop,
                                          int row, uintptr_t *out)
{
    assert(type == Property_String && row >= 0 && (unsigned)row < rows);
    fields++;
    *out = (uintptr_t)(row == 23 ? (prop == SongTitle ? "שלום 🎵" : "😀") : "text");
    return 1;
}

static void drain_list(void)
{
    unsigned batches = 0;
    while (preload.timer) {
        assert(++batches <= (WINDOW + BATCH - 1) / BATCH);
        list_batch(NULL);
        if (timer)
            fill(NULL);
    }
}

static void list_test(void)
{
    uint64_t storage[24] = {0}, model[8] = {0};
    uint8_t *table = (uint8_t *)storage + 4;
    RV_FIELD(model, 0, void *) = table;
    RV_FIELD(model, MediaListSelection_model, void *) = model;
    RV_FIELD(table, List_property_method, void *) = (void *)list_count;
    rows = 24;
    list_observe(NULL, model, SongTitle, 0);
    assert(!preload.timer);
    emoji_mode(NULL, EMOJI_COLOUR);
    unsigned before = redraws;
    list_observe(NULL, model, SongTitle, 0);
    list_observe(NULL, model, SongArtist, 0);
    assert(!fields && preload.timer && !timer);
    drain_list();
    assert(fields == rows * 2 && count == 2 && before == redraws);
    assert(prepare("🎵😀") && !timer);
    for (unsigned i = 0; i < rows; i++)
        list_observe(NULL, model, SongTitle, i);
    assert(!preload.timer);
    emoji_prefetch("🍔");
    assert(prepare("🍔") && timer);
    fill(NULL);
    assert(redraws == before + 1);
    list_forget(NULL, model);
    rows = 100000;
    fields = 0;
    list_observe(NULL, model, SongTitle, 50000);
    drain_list();
    assert(fields == WINDOW);
    list_observe(NULL, model, SongTitle, 50012);
    drain_list();
    assert(fields == WINDOW + 12);
    list_observe(NULL, model, SongTitle, 50000);
    drain_list();
    assert(fields == WINDOW + 24);
    list_observe(NULL, model, SongTitle, 99999);
    drain_list();
    assert(fields == WINDOW + 24 + 17);
    list_observe(NULL, model, SongTitle, 0);
    RV_FIELD(model, MediaListSelection_model, void *) = NULL;
    drain_list();
    assert(fields == WINDOW + 24 + 17);
    RV_FIELD(model, MediaListSelection_model, void *) = model;
    list_forget(NULL, model);
    fail_timer = 1;
    list_observe(NULL, model, SongTitle, 0);
    assert(!preload.model);
    fail_timer = 0;
    list_observe(NULL, model, SongTitle, 0);
    list_forget(NULL, model);
    assert(!preload.timer && !preload.model);
    emoji_mode(NULL, EMOJI_COLOUR);
    char face[] = "😀";
    for (unsigned i = 0; i < CACHE; i++, face[3]++)
        cold(face, 1);
    assert(prepare("😀") && !timer);
    before = redraws;
    emoji_prefetch("🍔");
    assert(timer);
    fill(NULL);
    assert(before == redraws && prepare("😀🍔") && line.count == 2 && !timer);
    emoji_mode(NULL, EMOJI_OFF);
    assert(!live);
}

/* The first tile after a pause comes off the UI task, even with the disk
 * powered: it may be spinning up. The others follow on the UI task. */
static void spin_up_test(void)
{
    emoji_mode(NULL, EMOJI_COLOUR);
    asleep = 0;
    now += AWAKE_US;
    assert(prepare("🍔😀🔥"));
    unsigned before = reads;
    fill(NULL);
    assert(async.done && reads == before);
    deliver(RV_OK);
    assert(!async.done && !loading && reads == before + 6);
    assert(prepare("🍔😀🔥") && line.count == 3);

    /* Soon after, a new tile loads at once. */
    now += AWAKE_US - 1;
    assert(prepare("🎵") && timer);
    fill(NULL);
    assert(!async.done && reads == before + 8 && prepare("🎵"));
    before = ui_reads;

    /* Later, or once the disk sleeps, it does not. */
    for (int slept = 0; slept < 2; slept++) {
        now += slept ? 0 : 1;
        asleep = slept;
        assert(prepare(slept ? "🚗" : "🎸") && timer);
        fill(NULL);
        assert(async.done && ui_reads == before);
        deliver(RV_OK);
    }

    /* A tile from the firmware's sector cache came while the disk slept. The
     * disk then spins up for another reader. */
    asleep = 0;
    assert(prepare("🌍") && timer);
    fill(NULL);
    assert(async.done && ui_reads == before);
    deliver(RV_OK);
    assert(!async.done && ui_reads == before);

    emoji_mode(NULL, EMOJI_OFF);
}

static void asleep_test(void)
{
    emoji_mode(NULL, EMOJI_COLOUR);
    asleep = 1;
    assert(prepare("🍔😀🔥") && timer);
    unsigned before = reads, drawn = redraws;
    fill(NULL);
    assert(async.done && !timer && reads == before);
    /* A new emoji during the read waits for it. */
    assert(prepare("🎵") && !timer);
    assert(async.done && redraws == drawn);
    asleep = 0;
    deliver(RV_OK);
    assert(!async.done && !loading && redraws > drawn && reads > before);
    assert(prepare("🍔😀🔥🎵") && !timer && line.count == 4);
    for (unsigned i = 0; i < 4; i++)
        assert(line.marks[i].tile->state == READY);

    /* The disk stays asleep: every tile comes off the UI task. */
    emoji_mode(NULL, EMOJI_COLOUR);
    asleep = 1;
    assert(prepare("🍔😀"));
    before = ui_reads;
    fill(NULL);
    for (int i = 0; i < 2; i++)
        deliver(RV_OK);
    assert(!async.done && ui_reads == before && prepare("🍔😀") && line.count == 2);

    /* A failed read leaves the tile missing and goes on. */
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(prepare("🍔"));
    fill(NULL);
    deliver(RV_NOT_FOUND);
    assert(!async.done && !loading && !prepare("🍔"));

    /* The file task takes no work: the tile loads on the UI task. */
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(prepare("🍔"));
    fail_async = 1;
    fill(NULL);
    assert(!async.done && !loading && prepare("🍔"));
    fail_async = 0;

    /* Turned off during a read. */
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(prepare("🍔"));
    fill(NULL);
    assert(async.done);
    emoji_mode(NULL, EMOJI_OFF);
    assert(!async.done && !loading && !live);
    asleep = 0;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    ran = 1; /* the disk runs, except in the tests that say otherwise */
    root = argv[1];
    filter_test();
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(!prepare("Latin 123 שלום") && !head);
    assert(!prepare("\xed\xa0\xbc") && !prepare("\xf0\x9f") && !prepare("❤︎"));
    assert(!prepare("∑ ⌘ ■ ★ ① 🍔") && !head);
    assert(!prepare("⌘ ■ ★ 123 … © ® 中文") && !head);
    assert(!prepare("\xf4\x90\x80\x80") && !prepare("\xe0\x80\x80"));
    assert(!prepare("\xed\xb0\x80") && !prepare("\xed\xa0\x80\xed\xb0"));
    char long_label[FIELD_BYTES + 1];
    memset(long_label, 'x', FIELD_BYTES);
    memcpy(long_label + FIELD_BYTES - 4, "😀", 5);
    assert(!prepare(long_label) && !head);
    cold("A 🍔 B 🔥", 2);
    assert(reads == 4 && bytes_read == 2 * (BUCKET + MASK + RGB));
    assert(!strcmp(line.text, "A      B     "));
    assert(prepare("\xed\xa0\xbc\xed\xbd\x94") && !timer);
    cold("❤️🎵😀🇩🇪👩‍💻👍🏾1️⃣", 7);
    paint_test();
    assert(prepare("B ❤️ test long"));
    int advance = GraphicsContext_MeasureUtf8(NULL, line.text);
    assert(marquee_left(NULL, line.text, advance + 5, 0, 0) == 5);
    assert(marquee_left(NULL, line.text, advance + 5, 0, 7) == -2);
    assert(marquee_left(NULL, line.text, advance + 5, 90, 0) == 95);
    assert(prepare("😀 long title"));
    advance = GraphicsContext_MeasureUtf8(NULL, line.text);
    assert(marquee_left(NULL, line.text, advance + 5, 0, 0) == 5);
    assert(marquee_left(NULL, line.text, advance, 0, 0) == 0);
    assert(prepare("שלום 🎵") && !strcmp(line.text, "     םולש"));
    assert(line.marks[0].offset == 0);
    /* Three-byte emoji make the longest line. */
    char full[FIELD_BYTES];
    memset(full, 'x', sizeof full - 1);
    full[sizeof full - 1] = 0;
    for (unsigned i = 0; i < EMOJI_LIMIT; i++)
        memcpy(full + sizeof full - 1 - (i + 1) * 3, "⌚", 3);
    assert(prepare(full) && line.count == EMOJI_LIMIT);
    assert(strlen(line.text) == LINE_BYTES - 1);
    assert(line.marks[EMOJI_LIMIT - 1].offset == LINE_BYTES - 1 - GAP);
    uint8_t shaded[RGB + MASK];
    assert(prepare("😀"));
    memcpy(shaded, line.marks[0].tile->pixels, sizeof shaded);
    placeholder_test();
    emoji_mode(NULL, EMOJI_FLAT);
    assert(!count && !head);
    cold("❤️🎵😀🇩🇪👩‍💻👍🏾1️⃣", 7);
    assert(prepare("😀"));
    assert(memcmp(shaded, line.marks[0].tile->pixels, sizeof shaded));
    paint_test();
    placeholder_test();
    emoji_mode(NULL, EMOJI_MONO);
    assert(!count && !head);
    cold("🍔❤️🎵🔥😀", 5);
    assert(count == 5);
    paint_test();
    placeholder_test();
    emoji_mode(NULL, EMOJI_OFF);
    assert(!prepare("🍔") && !count);
    assert(!prepare("A 🍔 B 🔥"));
    assert(prepare("שלום 🎵") && !strcmp(line.text, "  םולש"));
    assert(prepare("שלום \xed\xa0\xbc\xed\xbe\xb5") && !strcmp(line.text, "  םולש"));
    assert(prepare("אב👩‍💻גד") && !strcmp(line.text, "דג בא"));
    assert(prepare("🎵שלום") && !strcmp(line.text, "םולש "));
    assert(!line.count && !count && !head && !timer);
    emoji_mode(NULL, EMOJI_COLOUR);
    fail_alloc = 1;
    assert(!prepare("🍔"));
    fail_alloc = 0;
    fail_timer = 1;
    assert(!prepare("🍔") && !live);
    fail_timer = 0;
    assert(prepare("🍔"));
    fail_alloc = 1;
    fill(NULL);
    assert(!prepare("🍔") && !timer);
    fail_alloc = 0;
    emoji_mode(NULL, EMOJI_COLOUR);
    fail_read = 1;
    assert(prepare("🍔"));
    fill(NULL);
    assert(!prepare("🍔"));
    fail_read = 0;
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(prepare("🍔") && timer);
    emoji_mode(NULL, EMOJI_OFF);
    assert(!live && !timer);
    emoji_mode(NULL, EMOJI_COLOUR);
    char faces[CACHE + 1][5];
    for (unsigned i = 0; i <= CACHE; i++) {
        memcpy(faces[i], "😀", 5);
        faces[i][3] += i;
        prepare(faces[i]);
    }
    fill(NULL);
    unsigned before_reads = reads;
    for (unsigned i = 0; i <= CACHE; i++)
        prepare(faces[i]);
    assert(!timer && reads == before_reads);
    assert(prepare(faces[1]));
    prepare(faces[0]);
    cold(faces[0], 1);

    /* An emoji deferred before it loads leaves its placeholder. */
    emoji_mode(NULL, EMOJI_COLOUR);
    for (unsigned i = 1; i <= CACHE; i++)
        cold(faces[i], 1);
    assert(prepare(faces[0]) && timer);
    for (unsigned i = 1; i <= CACHE; i++)
        assert(prepare(faces[i]));
    unsigned drawn = redraws;
    fill(NULL);
    assert(redraws == drawn + 1 && !prepare(faces[0]) && !timer);
    emoji_mode(NULL, EMOJI_COLOUR);
    assert(!live);
    peak = 0;
    unsigned loaded = 0;
    for (unsigned cp = 0x1f300; cp < 0x1fb00 && loaded < 1000; cp++) {
        char text[] = {0xf0, 0x80 | (cp >> 12), 0x80 | ((cp >> 6) & 63),
                       0x80 | (cp & 63), 0};
        unsigned before = redraws;
        if (prepare(text) && timer)
            fill(NULL);
        if (before != redraws && head && head->state == READY)
            loaded++;
        assert(count <= CACHE * 2);
    }
    assert(loaded == 1000);
    cold("🍔", 1);
    emoji_mode(NULL, EMOJI_OFF);
    assert(!count && !head && !live);
    list_test();
    asleep_test();
    spin_up_test();
    assert(peak < 37 * 1024);
    printf("Emoji stress peak %u bytes, %u asset reads (%u bytes)\n", peak, reads,
           bytes_read);
    return 0;
}
