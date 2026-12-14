/* SPDX-License-Identifier: GPL-3.0-only */

#include "rv_libc.h"
#include "shared.h"

const rv_text_id balance_labels[BALANCE_STEPS] = {
    [0] = RV_TEXT(l_only),
    [1 ... BALANCE_CENTRE - 1] = RV_TEXT(left),
    [BALANCE_CENTRE] = RV_TEXT(center),
    [BALANCE_CENTRE + 1 ... BALANCE_STEPS - 2] = RV_TEXT(right),
    [BALANCE_STEPS - 1] = RV_TEXT(r_only),
};

const char *balance_label(rv_extension_handle self, uint32_t position)
{
    static char label[24];
    const char *text = rv_text(self, balance_labels[position]);
    if (position == 0 || position == BALANCE_CENTRE || position == BALANCE_STEPS - 1)
        return text;
    rv_format(label, sizeof label, text,
              (unsigned)(position < BALANCE_CENTRE ? BALANCE_CENTRE - position
                                                   : position - BALANCE_CENTRE));
    return label;
}
