/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef ACCENT_ART_H
#define ACCENT_ART_H
#include <stdint.h>

/* Tints the stock accent artwork with its role, skipping bitmaps set in
 * `skip` (replaced by the pack), and sets each one it touched in `touched`.
 * Expects stock pixels. */
void accent_art_tint(const uint32_t *skip, uint32_t *touched);

#endif
