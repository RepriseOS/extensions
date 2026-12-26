/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

extern rv_extension_handle self;

/* Turns off what a reset would cut off with a noise: the audio chip, and the supply of a
 * dock. With the music paused; takes a little more than 3 s. UI task. */
void quiet_start(void);
int quiet_is_done(void);
/* Everything on again. */
void quiet_end(void);
