/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef RENDER_H
#define RENDER_H
#include <stdint.h>

/* The draw hooks: the colour sites that map the stock colours to the roles in
 * force, the blits that colour highlighted tinted art and the flat cover.
 * Bound while a look other than stock light is on, unbound otherwise, so
 * the stock look draws without them; 1 when the hooks are as asked. */
int render_bind(int on);
/* The colour behind Cover Flow and album art, four bytes. */
void render_background(uint8_t *rgba);

/* A channel as the 16.16 fraction GL takes. */
int32_t render_fraction(uint8_t channel);

#endif
