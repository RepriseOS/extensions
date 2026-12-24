/* SPDX-License-Identifier: GPL-3.0-only */

/* Settings > Extensions > Usage: a page in the style of Settings > About
 * (rv_gfx_about_top) with the memory used and free on the band, then a bar
 * drawn from the About screen's capacity pieces and a legend with each part's
 * size. The parts are Apple's heap use (mostly the music library), the playback
 * cache (the block cache, carved from the heap), the core (the runtime image
 * and the heap of its own screens), the extensions (what each one holds) and
 * the free heap. Figures are read on every draw. Select does nothing and Menu
 * goes back. */

#include "browse.h"
#include "osos-2.0.5.h"
#include "reprise.h"

static uint32_t heap_word(uint32_t field)
{
    return *(uint32_t *)((uint8_t *)MainHeap + field);
}

#define BAND_TOP 33 /* 8 px above the stock band; the bar and legend fit below */
/* The icon is decoded on its first draw; at this y the band and the 79-row
 * icon box lie above the canvas. */
#define DECODE_TOP (-80)

/* The bar: a left cap, a stretched fill and a right cap per colour set, 16 px
 * caps as the About screen draws them. */
#define BAR_LEFT 14
#define BAR_TOP 104
#define CAP 16
#define MIN_PART 3 /* the core and the extensions are a few hundred KB of 50 MB */
#define LEGEND_LEFT 18
#define LEGEND_TOP 142
#define LEGEND_STEP 16
#define WHITE 0xffffffffu

enum { APPLE, PLAYBACK, CORE, EXTENSIONS, FREE, PARTS };

static const struct {
    rv_text_id label;
    uint32_t pieces, swatch;
} parts[PARTS] = {
    [APPLE] = {RV_TEXT(library_and_system), RES_Capacity_Audio_Segment,
               RES_Capacity_Audio_Swatch_Bitmap},
    [PLAYBACK] = {RV_TEXT(playback_cache), RES_Capacity_Other_Segment,
                  RES_Capacity_Other_Swatch_Bitmap},
    [CORE] = {RV_TEXT(core), RES_Capacity_Video_Segment,
              RES_Capacity_Video_Swatch_Bitmap},
    [EXTENSIONS] = {RV_TEXT(extensions), RES_Capacity_Photos_Segment,
                    RES_Capacity_Photos_Swatch_Bitmap},
    [FREE] = {0, RES_Capacity_Free_Segment, 0},
};

static const void *piece(uint32_t id)
{
    return ResourceService_GetBitmap(UI_GetResourceService(), id);
}

static int rows_of(const void *bmap)
{
    const int32_t *bounds = (const int32_t *)((const uint8_t *)bmap + BMap_bounds);
    return bounds[2] - bounds[0];
}

/* The heap every installed extension holds. */
static uint32_t extension_bytes(void)
{
    uint32_t total = 0, count = RV_OPTIONAL(reprise_extension_count, 0);
    for (uint32_t i = 0; i < count; i++) {
        struct reprise_extension e = {0};
        if ((reprise_extension)(i, &e))
            total += e.live;
    }
    return total;
}

static void measure_parts(uint32_t *bytes)
{
    uint32_t used = heap_word(MainHeap_used_bytes);
    bytes[CORE] = RV_OPTIONAL(reprise_core_bytes, 0);
    bytes[EXTENSIONS] = reprise_extension ? extension_bytes() : 0;
    /* Each block also has a 16-byte list node. */
    bytes[PLAYBACK] = BlockCache_GetTotalBlocks() * (BlockCache_GetBlockBytes() + 16);
    uint32_t ours = bytes[EXTENSIONS] + bytes[PLAYBACK] + bytes[CORE];
    bytes[APPLE] = used > ours ? used - ours : 0;
    bytes[FREE] = heap_word(MainHeap_free_bytes);
}

/* Widths in proportion, at least MIN_PART for a part that is there and a cap
 * for the parts at the ends; the largest part gives up what that takes. */
static void layout_parts(const uint32_t *bytes, int width, int *widths)
{
    uint32_t total = 0;
    for (int i = 0; i < PARTS; i++)
        total += bytes[i] / 1024;
    int sum = 0, largest = 0;
    for (int i = 0; i < PARTS; i++) {
        int minimum = i == APPLE || i == FREE ? CAP : bytes[i] ? MIN_PART : 0;
        /* In KB, so the product fits 32 bits. */
        widths[i] = total ? (int)(bytes[i] / 1024 * (uint32_t)width / total) : 0;
        if (widths[i] < minimum)
            widths[i] = minimum;
        sum += widths[i];
        if (widths[i] > widths[largest])
            largest = i;
    }
    widths[largest] += width - sum;
}

static void draw_bar(int width, const uint32_t *bytes)
{
    int widths[PARTS], x = BAR_LEFT;
    layout_parts(bytes, width - 2 * BAR_LEFT, widths);
    for (int i = 0; i < PARTS; i++) {
        const void *left = piece(parts[i].pieces), *fill = piece(parts[i].pieces + 1),
                   *right = piece(parts[i].pieces + 2);
        if (!left || !fill || !right || !widths[i])
            continue;
        int from = x, to = x + widths[i];
        if (i == APPLE) {
            rv_gfx_bmap_rows(from, BAR_TOP, left, rows_of(left), 0);
            from += CAP;
        }
        if (i == FREE)
            to -= CAP;
        rv_gfx_bmap_tile(from, BAR_TOP, to - from, fill);
        if (i == FREE)
            rv_gfx_bmap_rows(to, BAR_TOP, right, rows_of(right), 0);
        x += widths[i];
    }
}

/* One line per part but free: its swatch, its name and its size. */
static void draw_legend(int width, const uint32_t *bytes)
{
    int text_height = rv_gfx_line_height(RV_FONT_TITLE);
    rv_color ink = rv_gfx_stock_text(WHITE);
    for (int i = 0; i < FREE; i++) {
        int y = LEGEND_TOP + LEGEND_STEP * i;
        const void *swatch = piece(parts[i].swatch);
        if (swatch)
            rv_gfx_bmap_rows(LEGEND_LEFT, y + (text_height - rows_of(swatch)) / 2,
                             swatch, rows_of(swatch), 0);
        char size[16];
        put_size(size, size + sizeof size, bytes[i]);
        rv_gfx_text(LEGEND_LEFT + 20, y, RV_FONT_TITLE, ink,
                    rv_text(self, parts[i].label));
        rv_gfx_text(width - LEGEND_LEFT - rv_gfx_measure(RV_FONT_TITLE, size), y,
                    RV_FONT_TITLE, ink, size);
    }
}

/* `bytes` as "6.0 KB" in template `id`; returns the new end. */
static char *put_sized(char *out, const char *end, rv_text_id id, uint32_t bytes)
{
    char size[16];
    put_size(size, size + sizeof size, bytes);
    return put_template(out, end, id, size, NULL);
}

static char *put_used(char *out, const char *end, const uint32_t *bytes)
{
    return put_sized(out, end, RV_TEXT(used),
                     bytes[APPLE] + bytes[CORE] + bytes[EXTENSIONS] + bytes[PLAYBACK]);
}

char *usage_used(char *out, const char *end)
{
    return put_sized(out, end, RV_TEXT(used),
                     reprise_extension ? extension_bytes() : 0);
}

void usage_draw(const struct rv_context *ctx, int width, int height)
{
    (void)ctx;
    (void)height;
    uint32_t bytes[PARTS];
    char used[24], available[24];
    /* The icon is decoded into this extension's memory on its first draw. A
     * call above the canvas decodes it before measuring and draws nothing.
     * The first frame counts it as the rest do. */
    rv_gfx_about_top(DECODE_TOP, width, NULL, NULL, RV_BITMAP("extensions"));
    measure_parts(bytes);
    put_used(used, used + sizeof used, bytes);
    put_sized(available, available + sizeof available, RV_TEXT(free), bytes[FREE]);
    rv_gfx_about_top(BAND_TOP, width, used, available, RV_BITMAP("extensions"));
    draw_bar(width, bytes);
    draw_legend(width, bytes);
}

int usage_input(const struct rv_context *ctx, const struct rv_input *in)
{
    (void)ctx;
    return in->button == RV_BUTTON_CENTER &&
           (in->kind == RV_INPUT_PRESS || in->kind == RV_INPUT_RELEASE);
}
