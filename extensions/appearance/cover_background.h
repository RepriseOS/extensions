/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef COVER_BACKGROUND_H
#define COVER_BACKGROUND_H
#include <stdint.h>

/* The background of Now Playing and Cover Flow, and the reflections that fade to it,
 * after a look change with one of the two open. */
void cover_background_view(void *view); /* before the album art view draws */
void cover_background_before(void);     /* before a look repaints the artwork */
void cover_background_follow(void);     /* once the new look is on */

#endif
