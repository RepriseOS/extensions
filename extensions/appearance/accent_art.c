/* SPDX-License-Identifier: GPL-3.0-only */

/* The stock accent artwork in the look's accent, for the switch module. */

#include "accent_art.h"
#include "pixel.h"
#include "style.h"
#include "switch.h"

enum {
    GRAY_CHROMA =
        24, /* below this (max minus min channel) a pixel is grey: letters, gloss, shadows */
    FULL_CHROMA = 96, /* from here on a pixel is fully recoloured; between, blended */
    BRIGHTNESS_MAX = 255 * 256,
    /* Stock accent art is shaded around the stock accent fill, (35, 108, 197). */
    STOCK_ACCENT_BRIGHTNESS = 54 * 35 + 183 * 108 + 19 * 197,
};

/* Moves `color` toward white or black by how much brighter or darker the stock
 * pixel is than the stock blue, so that blue becomes `color` exactly and the
 * art keeps its gradients. */
static void colorize(uint8_t *bgra, const uint8_t *color)
{
    static const uint8_t white[4] = {255, 255, 255, 255}, black[4] = {0, 0, 0, 255};
    uint8_t stock[4] = {bgra[2], bgra[1], bgra[0], 255}, shaded[4];
    int high = stock[0], low = stock[0];
    for (unsigned i = 1; i < 3; i++) {
        high = stock[i] > high ? stock[i] : high;
        low = stock[i] < low ? stock[i] : low;
    }
    int chroma = high - low;
    if (chroma < GRAY_CHROMA)
        return;
    int brightness = color_brightness(stock);
    if (brightness >= STOCK_ACCENT_BRIGHTNESS)
        main_module->color_mix(
            shaded, color, white,
            divide((unsigned)(brightness - STOCK_ACCENT_BRIGHTNESS) * 255,
                   reciprocal(BRIGHTNESS_MAX - STOCK_ACCENT_BRIGHTNESS)));
    else
        main_module->color_mix(
            shaded, color, black,
            divide((unsigned)(STOCK_ACCENT_BRIGHTNESS - brightness) * 255,
                   reciprocal(STOCK_ACCENT_BRIGHTNESS)));
    unsigned weight = chroma >= FULL_CHROMA
                          ? 255
                          : divide((unsigned)(chroma - GRAY_CHROMA) * 255,
                                   reciprocal(FULL_CHROMA - GRAY_CHROMA));
    main_module->color_mix(shaded, stock, shaded, weight);
    paint_bgra(bgra, shaded);
}

enum {
    /* Of 256: the dark day cell's hue strength, about the stock blue's share
     * inside the light cell. */
    DARK_CELL_HUE = 60,
};

enum {
    /* The stock accent fill's distance from its own grey, (-64, 9, 98) by
     * brightness: 256 over its squared length, 13781, is about 19 / 1024. */
    STOCK_TINT_RED = -64,
    STOCK_TINT_GREEN = 9,
    STOCK_TINT_BLUE = 98,
};

/* Swaps the stock blue in a bluish grey for `color`'s hue. The pixel keeps its
 * brightness. Its distance from grey along the stock accent becomes the same
 * share of `color`'s distance from its grey. */
static void retint(uint8_t *bgra, const uint8_t *color)
{
    uint8_t stock[4] = {bgra[2], bgra[1], bgra[0], 255};
    int grey = color_brightness(stock) >> 8, target = color_brightness(color) >> 8;
    int along = (stock[0] - grey) * STOCK_TINT_RED +
                (stock[1] - grey) * STOCK_TINT_GREEN +
                (stock[2] - grey) * STOCK_TINT_BLUE;
    if (along < 0)
        along = 0;
    int share = along * 19 >> 10; /* of 256 */
    uint8_t out[3];
    for (unsigned i = 0; i < 3; i++)
        out[i] = (uint8_t)clamp(grey + ((color[i] - target) * share >> 8), 0, 255);
    paint_bgra(bgra, out);
}

/* Gives a grey pixel the hue of `color` at DARK_CELL_HUE. The pixel keeps its
 * brightness. */
static void hue(uint8_t *bgra, const uint8_t *color)
{
    int target = color_brightness(color) >> 8;
    uint8_t out[3];
    for (unsigned i = 0; i < 3; i++)
        out[i] = (uint8_t)clamp(
            bgra[2 - i] + ((color[i] - target) * DARK_CELL_HUE >> 8), 0, 255);
    paint_bgra(bgra, out);
}

/* Opens the four corners of an ARGB cell drawn for a white page. Each white
 * corner pixel turns clear. Apple blends the pixels beside it on either edge
 * toward that white. Each one lighter than the pixel further in takes that
 * pixel's colour. Its alpha shrinks by the share of colour the blend kept. On
 * another page the corners round off without a light rim. */
static void open_corners(uint32_t index)
{
    uint32_t width, height, stride;
    uint8_t *rows = main_module->catalog_argb(index, &width, &height, &stride);
    if (!rows || width < 3 || height < 3)
        return;
    for (unsigned corner = 0; corner < 4; corner++) {
        uint32_t x = corner & 1 ? width - 1 : 0, y = corner & 2 ? height - 1 : 0;
        int dx = corner & 1 ? -1 : 1, dy = corner & 2 ? -1 : 1;
        uint8_t *at = rows + y * stride + x * 4;
        if (at[0] == 255 && at[1] == 255 && at[2] == 255)
            at[3] = 0;
        for (unsigned axis = 0; axis < 2; axis++) {
            int step = axis ? dy * (int)stride : dx * 4;
            uint8_t *edge = at + step, *inner = at + 2 * step;
            /* Red is the channel the blue cell keeps furthest from white. */
            if (edge[2] <= inner[2] || inner[2] >= 250)
                continue;
            unsigned share =
                divide((255u - edge[2]) * 255, reciprocal(255u - inner[2]));
            edge[0] = inner[0];
            edge[1] = inner[1];
            edge[2] = inner[2];
            edge[3] = (uint8_t)div255(edge[3] * share);
        }
    }
}

void accent_art_tint(const uint32_t *skip, uint32_t *touched)
{
    uint32_t index;
    uint8_t role;
    /* Classic dark derives its accent-text art in its own accent. Every
     * accent repaints it there and keeps the derived coverage. Its day cells
     * take the accent fill's hue, except under Mono. The art lives in the
     * pack's bitmaps, which every look switch derives again. An accent change
     * in Classic dark is a look switch. */
    int classic_dark = main_module->style_dark() && !main_module->style_from_theme();
    for (uint32_t i = 0; classic_dark && catalog_accent_art(i, &index, &role); i++) {
        if (index >= RVT_CATALOG_MAX || !bit_test(skip, index))
            continue;
        /* Classic dark substitutes white play and pause glyphs. Mono keeps
         * them white; painting keeps their alpha. */
        if (role == RVT_ROLE_ACCENT_TEXT ||
            (role == ACCENT_PLAYBACK && !main_module->style_mono()))
            main_module->tint_each_pixel(
                index, paint_bgra, main_module->style_color(RVT_ROLE_ACCENT_TEXT));
        else if (role == ACCENT_HUE && !main_module->style_mono())
            main_module->tint_each_pixel(
                index, hue, main_module->style_color(RVT_ROLE_ACCENT_FILL));
    }
    /* The selected day's cell rounds its corners toward the stock white grid;
     * Classic dark's grid shows through them. */
    uint32_t hilite = main_module->catalog_calendar_cell(CALENDAR_HILITE);
    if (classic_dark && hilite < RVT_CATALOG_MAX && !bit_test(skip, hilite)) {
        open_corners(hilite);
        bit_set(touched, hilite);
    }
    if (!main_module->style_accent_art_active())
        return;
    /* White highlight art follows on_accent only where it is not white, as
     * under Mono. Tinted bitmaps are in `skip`: the pack prepared them. */
    const uint8_t *on_accent = main_module->style_color(RVT_ROLE_ON_ACCENT);
    int white_on_accent =
        on_accent[0] == 255 && on_accent[1] == 255 && on_accent[2] == 255;
    for (uint32_t i = 0; catalog_accent_art(i, &index, &role); i++) {
        if (index >= RVT_CATALOG_MAX || bit_test(skip, index) ||
            role == RVT_ROLE_ACCENT_TEXT)
            continue;
        if (role == RVT_ROLE_ON_ACCENT) {
            if (white_on_accent)
                continue;
            main_module->tint_each_pixel(index, paint_bgra, on_accent);
        } else if (role == ACCENT_HUE) {
            main_module->tint_each_pixel(
                index, retint, main_module->style_color(RVT_ROLE_ACCENT_FILL));
        } else {
            if (role == ACCENT_PLAYBACK)
                role = RVT_ROLE_ACCENT_FILL;
            main_module->tint_each_pixel(index, colorize,
                                         main_module->style_color((enum rvt_role)role));
        }
        bit_set(touched, index);
    }
}
