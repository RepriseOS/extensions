/* SPDX-License-Identifier: GPL-3.0-only */

/* Settings > Extensions > Usage: a page in the style of Settings > About
 * (rv_gfx card) with the memory used and free on the band, then a bar drawn
 * from the About screen's capacity pieces and a legend with each part's size.
 * The parts are Apple's heap use (mostly the music library), the playback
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
    const char *label;
    uint32_t pieces, swatch;
} parts[PARTS] = {
    [APPLE] = {"Library and system", RES_Capacity_Audio_Segment,
               RES_Capacity_Audio_Swatch_Bitmap},
    [PLAYBACK] = {"Playback cache", RES_Capacity_Other_Segment,
                  RES_Capacity_Other_Swatch_Bitmap},
    [CORE] = {"Core", RES_Capacity_Video_Segment, RES_Capacity_Video_Swatch_Bitmap},
    [EXTENSIONS] = {"Extensions", RES_Capacity_Photos_Segment,
                    RES_Capacity_Photos_Swatch_Bitmap},
    [FREE] = {NULL, RES_Capacity_Free_Segment, 0},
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
        struct reprise_extension e = {.size = sizeof e};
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

static void draw_bar(const struct rv_gfx *g, int width, const uint32_t *bytes)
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
            g->bmap_rows(from, BAR_TOP, left, rows_of(left), 0);
            from += CAP;
        }
        if (i == FREE)
            to -= CAP;
        g->bmap_tile(from, BAR_TOP, to - from, fill);
        if (i == FREE)
            g->bmap_rows(to, BAR_TOP, right, rows_of(right), 0);
        x += widths[i];
    }
}

/* One line per part but free: its swatch, its name and its size. */
static void draw_legend(const struct rv_gfx *g, int width, const uint32_t *bytes)
{
    int text_height = g->line_height(RV_FONT_TITLE);
    for (int i = 0; i < FREE; i++) {
        int y = LEGEND_TOP + LEGEND_STEP * i;
        const void *swatch = piece(parts[i].swatch);
        if (swatch)
            g->bmap_rows(LEGEND_LEFT, y + (text_height - rows_of(swatch)) / 2, swatch,
                         rows_of(swatch), 0);
        char size[16];
        put_size(size, size + sizeof size, bytes[i]);
        g->text(LEGEND_LEFT + 20, y, RV_FONT_TITLE, WHITE, parts[i].label);
        g->text(width - LEGEND_LEFT - g->measure(RV_FONT_TITLE, size), y, RV_FONT_TITLE,
                WHITE, size);
    }
}

static char *put_used(char *out, const char *end, const uint32_t *bytes)
{
    return put_text(
        put_size(out, end,
                 bytes[APPLE] + bytes[CORE] + bytes[EXTENSIONS] + bytes[PLAYBACK]),
        end, " Used");
}

char *usage_used(char *out, const char *end)
{
    return put_text(put_size(out, end, reprise_extension ? extension_bytes() : 0), end,
                    " Used");
}

void usage_draw(const struct rv_context *ctx, const struct rv_gfx *g, int width,
                int height)
{
    (void)ctx;
    uint32_t bytes[PARTS];
    char used[24], available[24];
    /* The icon is decoded into this extension's memory on its first draw:
     * draw it before measuring, so the first frame counts it as the rest do. */
    g->card(width, height, "", "", RV_BITMAP("extensions"));
    measure_parts(bytes);
    put_used(used, used + sizeof used, bytes);
    put_text(put_size(available, available + sizeof available, bytes[FREE]),
             available + sizeof available, " Free");
    g->card(width, height, used, available, RV_BITMAP("extensions"));
    draw_bar(g, width, bytes);
    draw_legend(g, width, bytes);
}

int usage_input(const struct rv_context *ctx, const struct rv_input *in)
{
    (void)ctx;
    return in->button == RV_BUTTON_CENTER &&
           (in->kind == RV_INPUT_PRESS || in->kind == RV_INPUT_RELEASE);
}
