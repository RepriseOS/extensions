/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

extern rv_extension_handle self;

/* Turns off what a reset would cut off with a noise: the audio chip, and the supply of a
 * dock, which goes down within `fall` ms, or stays for 0. With the music paused; takes 2 s
 * longer than the fall. UI task. */
void quiet_start(uint32_t fall);
int quiet_is_done(void);
/* Everything on again. */
void quiet_end(void);
