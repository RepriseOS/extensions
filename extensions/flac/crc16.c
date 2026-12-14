/* SPDX-License-Identifier: GPL-3.0-only */
#include "flac.h"

/* Pack adjacent contributions so ARM can use scaled word loads.
 * The upper half advances one more zero byte than the lower half. */
static const uint32_t table[4][256] = {
#include "crc16-table.h"
};

uint16_t flac_crc16(const uint8_t *at, uint32_t bytes)
{
    uint32_t crc = 0;
    while (bytes >= 8) {
        uint32_t odd = table[3][(crc >> 8) ^ at[0]] ^ table[2][at[2]] ^
                       table[1][at[4]] ^ table[0][at[6]];
        uint32_t even = table[3][(crc ^ at[1]) & 255] ^ table[2][at[3]] ^
                        table[1][at[5]] ^ table[0][at[7]];
        crc = (uint16_t)(even ^ (odd >> 16));
        at += 8;
        bytes -= 8;
    }
    while (bytes--)
        crc = (uint16_t)((crc << 8) ^ table[0][(crc >> 8) ^ *at++]);
    return (uint16_t)crc;
}
