/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BALANCE_SHARED_H
#define BALANCE_SHARED_H

#include "balance.h"
#include "rv_api.h"

enum {
    KEY_BALANCE = 1, /* int: the position, 0 to BALANCE_STEPS - 1 */
};

/* labels.c: the positions by name, "L only" to "R only". The positions
 * between take the side's template; balance_label fills in the decibels. */
extern const rv_text_id balance_labels[BALANCE_STEPS];
const char *balance_label(rv_extension_handle self, uint32_t position);

#endif
