/* SPDX-License-Identifier: GPL-3.0-only */

/* Hands Apple's GL the loops in gl_texture_loops.S. Apple registers its fixed
 * loops from these two words when it builds the first screen, which is after
 * extensions start. */

#include "../fix.h"

void gl_bilinear_loop(void);
void gl_nearest_loop(void);

static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_GLTile_DrawBilinear_literal, gl_bilinear_loop),
    RV_HOOK_POINTER(RV_SITE_GLTile_DrawNearest_literal, gl_nearest_loop),
};

const struct fix gl_texture_loops = FIX(hooks);
