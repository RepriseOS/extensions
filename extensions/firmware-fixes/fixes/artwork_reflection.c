/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's reflection loop masks the pixel count to 16 bits after each pixel
 * and stores the 1.0 blend constant again before each pixel. A row starts
 * with a uint16_t width and skips an empty row, so the loop counts down
 * directly. Each later pixel reuses the row's 1.0 stack constant and still
 * passes through Apple's blend call.
 *
 * The three words work only together. They bind one at a time in this order,
 * and main.c unbinds them in reverse. With the row end branch written first,
 * a row drawn between two binds stops after one pixel. */

#include "../fix.h"

static const struct rv_hook hooks[] = {
    RV_HOOK_WORD(RV_SITE_ArtworkReflection_PixelCountShiftRight_word, 0xea000001), /* b row end */
    RV_HOOK_WORD(RV_SITE_ArtworkReflection_PixelCountDown_word, 0xe2577001),       /* subs r7, r7, #1 */
    RV_HOOK_WORD(RV_SITE_ArtworkReflection_PixelCountShiftLeft_word, 0x1afffff8),  /* bne pixel load */
};

const struct fix artwork_reflection = FIX(hooks);
