////////////////////////////////////////////////////////////////////////////
//                           **** WAVPACK ****                            //
//                  Hybrid Lossless Wavefile Compressor                   //
//              Copyright (c) 1998 - 2004 Conifer Software.               //
//                          All Rights Reserved.                          //
//      Distributed under the BSD Software License (see license.txt)      //
////////////////////////////////////////////////////////////////////////////

// Modified by RepriseOS contributors, 2026: float_values clips samples louder
// than twice full scale to 30 bits.

// float.c

#include "wavpack.h"

int read_float_info (WavpackStream *wps, WavpackMetadata *wpmd)
{
    int bytecnt = wpmd->byte_length;
    char *byteptr = wpmd->data;

    if (bytecnt != 4)
        return FALSE;

    wps->float_flags = *byteptr++;
    wps->float_shift = *byteptr++;
    wps->float_max_exp = *byteptr++;
    wps->float_norm_exp = *byteptr;
    return TRUE;
}

/* This function converts WavPack floating point data into standard Rockbox
 * 28-bit integers. Samples louder than twice full scale are clipped to 30
 * bits, the widest sample the codec library's halving filter takes.
 */

void float_values (WavpackStream *wps, int32_t *values, int32_t num_values)
{
    int shift = wps->float_max_exp - wps->float_norm_exp + wps->float_shift + 5;
    const int32_t peak = 1 << 29;

    if (shift > 0) {
        /* the range of values the shift keeps within 30 bits */
        int32_t high = shift < 29 ? (peak - 1) >> shift : 0;
        int32_t low = shift < 30 ? -(peak >> shift) : 0;

        if (shift > 31)
            shift = 31;

        while (num_values--) {
            int32_t value = *values;

            *values++ = value > high ? peak - 1 : value < low ? -peak :
                (int32_t) ((uint32_t) value << shift);
        }
    }
    else {
        if (shift < -31)
            shift = -31;

        while (num_values--) {
            int32_t value = *values >> -shift;

            *values++ = value > peak - 1 ? peak - 1 : value < -peak ? -peak : value;
        }
    }
}
