/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "tinfl.h"

struct png {
    tinfl_decompressor inflater;
    unsigned bpp, color, used, offset, row, colors;
    uint8_t palette[256][3], alpha[256];
    uint8_t dict[TINFL_LZ_DICT_SIZE];
    uint8_t raw[2][4 * MAX_SIDE + 1], rgb[2][3 * MAX_SIDE];
};
