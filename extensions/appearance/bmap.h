/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BMAP_H
#define BMAP_H
#include "catalog.h"

/* The layout of Apple's BMap of `size` bytes at `p`; 0 when the header does not describe
 * them. */
int bmap_layout(const uint8_t *p, uint32_t size, struct layout *b);

#endif
