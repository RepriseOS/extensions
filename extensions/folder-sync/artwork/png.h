/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED
#define FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED

#include "../tinfl.h"

#ifdef __cplusplus
extern "C" {
#endif

struct png {
    tinfl_decompressor inflater;
    unsigned bpp;
    unsigned color;
    unsigned used;
    unsigned offset;
    unsigned row;
    unsigned colors;
    uint8_t palette[256][3];
    uint8_t alpha[256];
    uint8_t dict[TINFL_LZ_DICT_SIZE];
    uint8_t raw[2][4 * MAX_SIDE + 1]; /* Filtered rows */
    uint8_t rgb[2][3 * MAX_SIDE];     /* Decoded rows */
};

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED */
