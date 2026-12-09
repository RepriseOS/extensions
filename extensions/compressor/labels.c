/* SPDX-License-Identifier: GPL-3.0-only */

#include "labels.h"
#include "rv_api.h"
#include "rv_libc.h"

extern rv_extension_handle self;

static const char *const ratios[RATIO_LABELS - 1] = {"2:1", "4:1", "6:1", "10:1"};

const char *compressor_label(int parameter, int index, char out[LABEL_BYTES])
{
    switch (parameter) {
    case PARAM_ON:
        return rv_text(self, index ? RV_TEXT_STOCK(on) : RV_TEXT_STOCK(off));
    case PARAM_THRESHOLD:
        rv_format_int(out, LABEL_BYTES, threshold_db(index), " dB");
        return out;
    case PARAM_RATIO:
        return index < RATIO_LABELS - 1 ? ratios[index] : rv_text(self, RV_TEXT(limit));
    case PARAM_KNEE:
        return rv_text(self, index ? RV_TEXT(soft) : RV_TEXT(hard));
    case PARAM_MAKEUP:
        return rv_text(self, index ? RV_TEXT_STOCK(auto) : RV_TEXT_STOCK(off));
    case PARAM_ATTACK:
        rv_format_int(out, LABEL_BYTES, (int)attack_ms(index), " ms");
        return out;
    default:
        rv_format_int(out, LABEL_BYTES, (int)release_ms(index), " ms");
        return out;
    }
}
