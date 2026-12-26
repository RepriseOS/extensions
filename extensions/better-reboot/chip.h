/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

/* The audio chip's power, as the OS switches it for its sleep. ChipPower_Down mutes the
 * headphones and the line output, waits 150 ms and turns the chip off, ChipPower_Up
 * turns it on again as it was. */
enum { ChipPower_Down = 3, ChipPower_Up = 4 };

#ifdef __arm__
#define AudioCodec_SetPowerMode ((int (*)(uint32_t))0x080a6bfc) /* raw: reversing#51 */
#else
int AudioCodec_SetPowerMode(uint32_t mode);
#endif
