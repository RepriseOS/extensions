/* SPDX-License-Identifier: GPL-3.0-only */

/* What the albums of Cover Flow are sorted by: a letter or a year for each row. */

#ifndef COVER_FLOW_QUICK_SCROLL_LABELS_H
#define COVER_FLOW_QUICK_SCROLL_LABELS_H
#include <stdint.h>

/* A label is 'A' to 'Z', one of these, or LABEL_YEAR plus a year. */
enum {
    LABEL_NONE = '!',   /* no text, or Chinese, Japanese or Korean */
    LABEL_DIGITS = '#', /* digits, symbols and the other scripts, or no year */
    LABEL_YEAR = 0x10000,
};

/* Looks at the albums of `browser` as they are now. The number of rows. */
uint32_t labels_open(void *browser);

/* The label of a row below the number labels_open returned. */
uint32_t label_of(uint32_t row);

/* The row a step to the next group (`direction` 1) or back (-1) leads to. Back stops at
 * the first row of the group first, and at the last row of rows without a label. A step
 * ends after 500 rows, in the same group if that is longer. */
uint32_t labels_step(uint32_t row, int direction);

#endif
