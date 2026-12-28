/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef COVER_FLOW_MEMORY_H
#define COVER_FLOW_MEMORY_H

#include "rv_api.h"

/* A block that an extension has while Cover Flow is on the screen and for a few seconds
 * after it. */

/* `changed` gets the block, all zero, before the first frame, and NULL when it goes. No
 * frame is being drawn then. Without free memory Cover Flow opens without a call, and
 * the next layout of Cover Flow tries again. Call it once, in the main module's entry. */
void cover_flow_memory_start(rv_extension_handle self, uint32_t bytes,
                             void (*changed)(void *block));

#endif
