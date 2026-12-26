/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef GLASS_VIEWS_H
#define GLASS_VIEWS_H
#include <stdint.h>

/* The glass of a theme's appearance: its section of RVT_GLASS_BYTES, checked, or NULL
 * for none. */
void glass_set(const uint8_t *section);
/* Draws the elements that are glass with the look's colours; after every switch and
 * accent change. */
void glass_follow(void);
/* Whether an element (enum rvt_glass_element) is glass, and the bytes of its pane. */
const uint8_t *glass_pane(unsigned element);
/* Whether the shuffle modes or the slider of Genius lie on glass instead of Apple's
 * well. */
int glass_holds(const void *view);

#endif
