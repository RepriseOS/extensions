/* SPDX-License-Identifier: GPL-3.0-only */

/* playback.colors of a cart: the colours of the playing track's cover. */

#include "shell.h"

#include "eapp_draw.h"
#include "eapp_media.h"
#include "../../shared/cover_color.h"

#define COVER_PIXELS 80
#define SAMPLE_BITS 4
#define PAPER_LUMA 40 /* dark enough for white text */

static uint32_t read_key; /* the track `colours` are of */
static int is_read, has_colours;
static uint32_t colours[3];

static uint32_t rgb_of(const uint8_t rgb[3], int part)
{
    return (uint32_t)(rgb[0] * part >> 8) << 16 | (uint32_t)(rgb[1] * part >> 8) << 8 |
           (uint32_t)(rgb[2] * part >> 8);
}

static int pick_colours(const struct eapp_bitmap *cover)
{
    uint8_t main[3];
    int bright;
    if (!cover ||
        !cover_color_pick(cover->pixels, (int)cover->width, (int)cover->height,
                          (int)cover->stride_pixels, SAMPLE_BITS, main, &bright))
        return 0;
    const int luma = color_luma(main[0], main[1], main[2]);
    colours[0] = rgb_of(main, luma > PAPER_LUMA ? PAPER_LUMA * 256 / luma : 256);
    colours[1] = 0xffffff;
    colours[2] = rgb_of(main, 256);
    return 1;
}

static int read_cover(uint64_t track)
{
    struct eapp_media_image *image = track ? eapp_media_artwork_find(track) : NULL;
    if (!image)
        return 0;
    fill_sound(); /* the picture comes from the disk */
    struct eapp_media_picture *picture =
        eapp_media_image_load(image, COVER_PIXELS, COVER_PIXELS);
    const int found = picture && pick_colours(eapp_media_picture_bitmap(picture));
    if (picture)
        eapp_media_picture_free(picture);
    eapp_media_image_close(image);
    fill_sound();
    return found;
}

/* The background, the text and the most vivid colour. 0 without music, a
 * cover or a hue in it; `out` keeps the engine's black and white then. */
int music_colours(void *ctx, uint32_t out[3])
{
    (void)ctx;
    if (eapp_music_state() == EAPP_MUSIC_STOPPED)
        return 0;
    const uint32_t key = music_track_key();
    if (!is_read || key != read_key) {
        is_read = 1;
        read_key = key;
        has_colours = read_cover(music_track_id());
    }
    for (int i = 0; has_colours && i < 3; i++)
        out[i] = colours[i];
    return has_colours;
}
