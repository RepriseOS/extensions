/* SPDX-License-Identifier: GPL-3.0-only */

/* Now Playing draws its cover with GLES into a 320 by 240 RGB565 buffer: the
 * tilted, reflected artwork, then smoothed lines along its edges. A round
 * cover gets the lines of cover_lines_smooth. A flat look copies the
 * artwork's pixels into the buffer, face on and unscaled where the stock
 * cover starts, and skips the edge lines. The look asks for it with a flag.
 * The Now Playing Cover setting can override the flag. */

#include "flat_cover.h"
#include "corner.h"
#include "cover_background.h"
#include "cover_corners.h"
#include "cover_lines.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "rvt.h"
#include "style.h"
#include <stddef.h>

enum {
    TARGET_WIDTH = 320,
    ART_SIZE = COVER_SIDE,
    ART_STRIDE = ART_SIZE * 2,
    FLAT_X = 18,
    FLAT_Y = 38
};

const rv_text_id now_playing_cover_labels[3] = {
    RV_TEXT(theme), RV_TEXT(np_cover, tilted), RV_TEXT(np_cover, flat)};
const rv_text_id now_playing_cover_captions[3] = {
    RV_TEXT(covers, use_theme_default), RV_TEXT(np_cover, tilted_with_reflection),
    RV_TEXT(np_cover, flat_cover)};
static int cover_choice; /* the setting */
static void *
    drawing_view; /* the album art view inside its draw, where the renderer is called */

void *flat_cover_view(void)
{
    return drawing_view;
}

void flat_cover_set(int value)
{
    cover_choice = value;
}

int flat_cover_flat(void)
{
    if (cover_choice == NP_COVER_THEME)
        return style_flags() & RVT_FLAG_FLAT_NOW_PLAYING;
    return cover_choice == NP_COVER_FLAT;
}

uint32_t flat_cover_view_draw(uint32_t view, uint32_t argument, uint32_t clip,
                              const void *next)
{
    cover_background_view((void *)view);
    drawing_view = (void *)view;
    uint32_t result = rv_hook_next(next, view, argument, clip, 0, 0, 0);
    drawing_view = NULL;
    return result;
}

/* The stock cover is a 128 by 128 RGB565 bitmap with packed rows; any other
 * image keeps the stock drawing. */
static int copyable(const uint8_t *image)
{
    const int32_t *bounds = (const int32_t *)(image + Bitmap_bounds);
    return RV_FIELD(image, Bitmap_format, uint16_t) == BMapFormat_RGB565 &&
           RV_FIELD(image, Bitmap_stride, uint32_t) == ART_STRIDE &&
           bounds[2] - bounds[0] == ART_SIZE && bounds[3] - bounds[1] == ART_SIZE;
}

/* One row of the cover. Only the rows of a corner have pixels to blend. */
static void copy_row(uint16_t *to, const uint16_t *from, int row, int reach)
{
    int edge = row < reach || row >= ART_SIZE - reach ? reach : 0;
    memcpy(to + edge, from + edge, (size_t)(ART_SIZE - 2 * edge) * sizeof *to);
    for (int i = 0; i < 2 * edge; i++) {
        int column = i < edge ? i : ART_SIZE - 1 - (i - edge);
        unsigned covered = eased_coverage(column, row, ART_SIZE, ART_SIZE, reach,
                                          cover_corners_round());
        to[column] = mix565(from[column], to[column], covered);
    }
}

uint32_t flat_cover_renderer_draw(uint32_t renderer, const void *next)
{
    if (!flat_cover_flat() || !drawing_view)
        return rv_hook_next(next, renderer, 0, 0, 0, 0, 0);
    const uint8_t *image = GLAlbumArtView_GetImage(drawing_view);
    void *buffer = NULL;
    if (image)
        GameGraphics_GetCurrentPixelBuffer(&buffer);
    if (!image || !buffer || !copyable(image))
        return rv_hook_next(next, renderer, 0, 0, 0, 0, 0);
    const uint16_t *pixels = RV_FIELD(image, Bitmap_pixels, const uint16_t *);
    uint16_t *target = (uint16_t *)buffer + FLAT_Y * TARGET_WIDTH + FLAT_X;
    int reach = cover_corners_reach();
    for (int row = 0; row < ART_SIZE; row++)
        copy_row(target + row * TARGET_WIDTH, pixels + row * ART_SIZE, row, reach);
    return 0;
}

uint32_t flat_cover_edge_lines(uint32_t buffer, const void *next)
{
    if (flat_cover_flat())
        return 0;
    const uint16_t *drops = cover_corners_drops();
    if (!drops)
        return rv_hook_next(next, buffer, 0, 0, 0, 0, 0);
    cover_lines_smooth(RV_FIELD(buffer, PixelBuffer_pixels, uint16_t *), drops);
    return 0;
}
