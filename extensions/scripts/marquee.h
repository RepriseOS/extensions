/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#include <stdint.h>

/* Apple's draw mode 0x23 indexes coverage by exclusive right minus x.
 * Mirror that one-based distance. The sixth pixel is already opaque. */
enum { FADE_COLUMNS = 5, MAX_MASK_ROWS = 32 };

struct saved_mask {
    uint8_t coverage[MAX_MASK_ROWS][FADE_COLUMNS];
};

static inline void fade_mask(struct saved_mask *saved, uint8_t *pixels, int stride,
                             int rows, int offset, int columns)
{
    static const uint8_t weights[FADE_COLUMNS] = {73, 110, 147, 184, 220};
    for (int i = 0; i < rows; ++i) {
        uint8_t *row = pixels + i * stride;
        for (int j = 0; j < columns; ++j) {
            saved->coverage[i][j] = row[j];
            row[j] = (row[j] * weights[offset + j]) >> 8;
        }
    }
}

static inline void restore_mask(const struct saved_mask *saved, uint8_t *pixels,
                                int stride, int rows, int columns)
{
    for (int i = 0; i < rows; ++i)
        for (int j = 0; j < columns; ++j)
            pixels[i * stride + j] = saved->coverage[i][j];
}
