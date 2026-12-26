/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef GLASS_VIEWS_H
#define GLASS_VIEWS_H
#include "rv_api.h"
#include <stdint.h>

/* The glass of a theme's appearance: its section of RVT_GLASS_BYTES, checked, or NULL
 * for none. */
void glass_set(const uint8_t *section);
/* Draws the elements that are glass with the look's colours; after every switch and
 * accent change. */
void glass_follow(void);
/* Whether an element (enum rvt_glass_element) is glass, and the bytes of its pane. */
const uint8_t *glass_pane(unsigned element);
/* Whether a view lies on glass, so that its colours are set here. */
int glass_holds(const void *view);

/* The Glass setting: Theme (what the look says), On (the default look in every theme and
 * Classic) or Off. It leaves the selection bar alone. */
enum { GLASS_THEME, GLASS_ON, GLASS_OFF, GLASS_CHOICES };

extern const rv_text_id glass_labels[GLASS_CHOICES];
extern const rv_text_id glass_captions[GLASS_CHOICES];
void glass_choose(int choice);

#endif
