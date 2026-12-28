/* SPDX-License-Identifier: GPL-3.0-only */

#include "style.h"

#define RGB(r, g, b) {r, g, b, 255}

/* Apple's colours for the base roles, background to icon_tint. The stock
 * screens draw in these colours, so the draw hooks recognise a stock draw by
 * them. They are the colours while no pack is loaded. */
static const uint8_t stock[RVT_ROLE_ICON_TINT + 1][4] = {
    RGB(255, 255, 255), RGB(0, 0, 0),      RGB(35, 108, 197),  RGB(49, 133, 208),
    RGB(255, 255, 255), RGB(35, 108, 197), RGB(126, 129, 131), RGB(49, 133, 208),
};
#undef RGB

/* The derived roles have no stock colour of their own; they read as text. */
const uint8_t *style_stock_color(enum rvt_role role)
{
    return stock[(unsigned)role <= RVT_ROLE_ICON_TINT ? role : RVT_ROLE_TEXT];
}
