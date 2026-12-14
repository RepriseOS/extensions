/* SPDX-License-Identifier: GPL-3.0-only */

#include "modes.h"

const rv_text_id mode_labels[CHANNELS_MODES] = {
    RV_TEXT_STOCK(stereo), RV_TEXT_STOCK(mono), RV_TEXT(left_only),
    RV_TEXT(right_only),   RV_TEXT(karaoke),    RV_TEXT(swap),
    RV_TEXT_STOCK(custom),
};
