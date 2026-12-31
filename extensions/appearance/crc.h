/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CRC_H
#define CRC_H
#include "osos-2.0.5.h"
#include <stdint.h>

/* Reflected CRC-32 over an inverted seed: start from 0xffffffff, invert the
 * result. */
static inline uint32_t crc32_update(uint32_t crc, const void *data, uint32_t size)
{
    return ~Zlib_Crc32(~crc, data, size);
}

#endif
