/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef COVER_LINES_H
#define COVER_LINES_H
#include <stdint.h>

/* Blends the upper and lower edge of the tilted cover in Now Playing's picture of 320
 * by 240, for a cover with round corners. `drops` is its curve (../shared/cover_curve.h). */
void cover_lines_smooth(uint16_t *pixels, const uint16_t *drops);

#endif
