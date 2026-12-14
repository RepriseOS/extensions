/* SPDX-License-Identifier: GPL-3.0-only */

#include "labels.h"
#include "rv_api.h"
#include "rv_libc.h"

extern rv_extension_handle self;

const char *channels_label(int parameter, int index, char out[LABEL_BYTES])
{
    if (parameter == PARAM_MODE)
        return rv_text(self, mode_labels[index]);
    rv_format_int(out, LABEL_BYTES, (int)width_percent(index), " %");
    return out;
}
