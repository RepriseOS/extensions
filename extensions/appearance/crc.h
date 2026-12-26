/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CRC_H
#define CRC_H
#include <stdint.h>

/* Reflected CRC-32 over an inverted seed: start from 0xffffffff, invert the
 * result. Both modules hold a copy: main sums a theme's header, the switch
 * module the artwork. */
uint32_t crc32_update(uint32_t crc, const void *data, uint32_t size);

#endif
