/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

extern rv_extension_handle self;

/* Darkens the screen and turns Apple's spinner over it, on a layer of the display
 * that the menus only use while they slide. What is below goes on undisturbed.
 * UI task. */

/* `text` goes below the spinner, in the font of the title bar; NULL for none. Does
 * nothing when it is there already, or when memory is short. */
void veil_show(const char *text);
void veil_hide(void);
