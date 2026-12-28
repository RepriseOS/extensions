/* SPDX-License-Identifier: GPL-3.0-only */

/* What Library Sorting offers other extensions through rv_extension_service. */

#ifndef LIBRARY_SORTING_SERVICE_H
#define LIBRARY_SORTING_SERVICE_H
#include <stdint.h>

#define LIBRARY_SORTING_ID "library-sorting"

struct library_sorting_service {
    /* The label album row `index` of `browser` is sorted by, as a counted UTF-16
     * string of up to four characters: the first letter of its artist or name, or a
     * year in four digits, '#' for no year. 0 when the rows are in Apple's order. */
    int (*jump_label)(void *browser, int index, uint16_t *counted);
};

#endif
