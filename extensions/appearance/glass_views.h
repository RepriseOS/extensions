/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef GLASS_VIEWS_H
#define GLASS_VIEWS_H
#include "rv_api.h"
#include <stdint.h>

/* The Glass setting: Theme (what the look says), On (the default look in every theme and
 * Classic) or Off. It leaves the selection bar alone. */
enum { GLASS_THEME, GLASS_ON, GLASS_OFF, GLASS_CHOICES };

extern const rv_text_id glass_labels[GLASS_CHOICES];
extern const rv_text_id glass_captions[GLASS_CHOICES];
/* The caption of the setting while its module did not load, or NULL. */
const char *glass_trouble(const struct rv_context *ctx, uint32_t value);
void glass_choose(int choice);

/* The glass of a theme's appearance: its section of RVT_GLASS_BYTES, checked, or NULL
 * for none. */
void glass_set(const uint8_t *section);
/* The bytes of its pane for the selection bar, NULL without one. */
const uint8_t *glass_pane_of_bar(void);
/* Draws the elements that are glass with the look's colours; after every switch and
 * accent change. */
void glass_follow(void);

/* The glass module, as glass_service describes. */
int glass_views_follow(int choice, const uint8_t *theme);
int glass_views_hold(const void *view);
/* The bytes of an element's pane (enum rvt_glass_element), NULL when it is not glass.
 * The selection bar is not among them. */
const uint8_t *glass_pane(unsigned element);

#endif
