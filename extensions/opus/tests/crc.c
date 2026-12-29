/* SPDX-License-Identifier: GPL-3.0-only */
/* The firmware's CRC table for the host tests. */
#include "osos-2.0.5.h"

uint32_t Crc32Msb_Table[256];

__attribute__((constructor)) static void build_table(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t crc = i << 24;
        for (int bit = 0; bit < 8; bit++)
            crc = crc << 1 ^ (crc >> 31 ? 0x04c11db7 : 0);
        Crc32Msb_Table[i] = crc;
    }
}
