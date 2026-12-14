/* SPDX-License-Identifier: GPL-3.0-only */

#include "rv_libc.h"
#include "shared.h"

const rv_text_id strength_labels[BASS_STRENGTHS] = {
    [BASS_OFF] = RV_TEXT_STOCK(off),
    [BASS_25 ... BASS_100] = RV_TEXT(percent),
};

const char *strength_label(rv_extension_handle self, uint32_t strength)
{
    static char label[16];
    const char *text = rv_text(self, strength_labels[strength]);
    if (strength == BASS_OFF)
        return text;
    rv_format(label, sizeof label, text, bass_percent(strength));
    return label;
}
