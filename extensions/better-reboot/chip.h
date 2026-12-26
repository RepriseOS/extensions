/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* The modes of AudioCodec_InitViaOps that the OS uses for its sleep. ChipPower_Down mutes
 * the headphones and the line output, waits 150 ms and turns the chip off, ChipPower_Up
 * turns it on again as it was. */
enum { ChipPower_Down = 3, ChipPower_Up = 4 };
