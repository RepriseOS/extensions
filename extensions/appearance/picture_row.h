/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef PICTURE_ROW_H
#define PICTURE_ROW_H
#include <stdint.h>

/* 44 opaque pixels from two rows of 55, each between two of theirs. `row` is the
 * place of the new row in its group: four of them come from five. */
void picture_row(uint32_t *out, const uint32_t *above, const uint32_t *below,
                 unsigned row);

#endif
