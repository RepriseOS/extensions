/* SPDX-License-Identifier: GPL-3.0-only */

/* outlines.c on the host: the Hebrew outlines asset and damaged copies of it. */

#include "outlines.c"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *asset;
static uint32_t asset_bytes;

void *(rv_asset_load)(rv_extension_handle self, const char *name, uint32_t *bytes)
{
    (void)self;
    assert(!strcmp(name, "outlines-hebr"));
    uint8_t *copy = malloc(asset_bytes);
    memcpy(copy, asset, asset_bytes);
    *bytes = asset_bytes;
    return copy;
}

void(rv_free)(rv_extension_handle self, void *block)
{
    (void)self;
    free(block);
}

static void read_asset(const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    static uint8_t data[1 << 16];
    asset_bytes = (uint32_t)fread(data, 1, sizeof data, file);
    fclose(file);
    asset = data;
}

static int loads(void)
{
    loaded[0] = (struct script_outlines){0};
    int ok = outlines_load(NULL, 0);
    free(loaded[0].data);
    loaded[0].data = NULL;
    return ok;
}

static int in_repertoire(uint32_t cp)
{
    return (cp >= 0x0591 && cp <= 0x05c7) || (cp >= 0x05d0 && cp <= 0x05ea) ||
           (cp >= 0x05f0 && cp <= 0x05f4);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    read_asset(argv[1]);

    assert(outlines_mul_fix(1000, 0x8000) == 500);
    assert(outlines_mul_fix(-3, 0x8000) == -2);
    assert(outlines_div_fix(1, 2) == 0x8000);
    assert(outlines_div_fix(-1, 3) == -0x5555);

    assert(outlines_load(NULL, 0) && outlines_loaded(0));
    assert(outlines_units_per_em(0) == 1000);
    for (uint32_t cp = scripts[0].first; cp <= scripts[0].last; ++cp)
        assert((outlines_glyph(0, cp) >= 0) == in_repertoire(cp));
    assert(outlines_glyph(0, 'A') < 0);

    /* At one 26.6 unit per font unit, each glyph's points are its own. */
    struct outline outline;
    for (uint32_t cp = scripts[0].first; cp <= scripts[0].last; ++cp) {
        if (!in_repertoire(cp))
            continue;
        assert(outlines_scale(0, outlines_glyph(0, cp), 0x10000, 0x10000, &outline));
        assert(outline.point_count <= OUTLINE_MAX_POINTS);
        for (int c = 0; c < outline.contour_count; ++c)
            assert(outline.contours[c] > (c ? outline.contours[c - 1] : -1));
        assert(!outline.contour_count ||
               outline.contours[outline.contour_count - 1] + 1 == outline.point_count);
        for (int i = 0; i < outline.point_count; ++i)
            assert(outline.tags[i] <= 1 && outline.points[i].x > -2000 &&
                   outline.points[i].x < 2000 && outline.points[i].y > -2000 &&
                   outline.points[i].y < 2000);
    }

    /* Double vav is two vavs, the second moved by its component offset. */
    struct outline vav;
    assert(outlines_scale(0, outlines_glyph(0, 0x05d5), 0x10000, 0x10000, &vav));
    assert(outlines_scale(0, outlines_glyph(0, 0x05f0), 0x10000, 0x10000, &outline));
    assert(outline.point_count == 2 * vav.point_count &&
           outline.contour_count == 2 * vav.contour_count);
    int32_t dx = outline.points[0].x - vav.points[0].x;
    assert(dx && dx % 64 == 0);
    for (int i = 0; i < vav.point_count; ++i) {
        assert(outline.points[i].x - vav.points[i].x == dx);
        assert(outline.points[vav.point_count + i].x == vav.points[i].x);
    }

    /* Refuse coordinates outside the safe range for bold vector math. */
    assert(!outlines_scale(0, outlines_glyph(0, 0x05d0), 32 << 16, 32 << 16,
                           &outline));
    free(loaded[0].data);
    loaded[0].data = NULL;

    /* Damaged copies are refused whole. */
    uint8_t *good = malloc(asset_bytes);
    memcpy(good, asset, asset_bytes);
    uint32_t good_bytes = asset_bytes;
    asset_bytes = good_bytes - 1;
    assert(!loads());
    asset_bytes = good_bytes;
    asset[4] = 1;
    asset[5] = 0;
    assert(!loads());
    memcpy(asset, good, good_bytes);
    asset[0] = 'X';
    assert(!loads());
    memcpy(asset, good, good_bytes);
    asset[10 + 2] = 0xff; /* the first character's glyph */
    asset[10 + 3] = 0xff;
    assert(!loads());
    memcpy(asset, good, good_bytes);
    assert(loads());
    free(good);
    return 0;
}
