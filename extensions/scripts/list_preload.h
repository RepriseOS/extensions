/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "rv_api.h"

/* Song, album, artist and playlist lists read emoji up to 32 rows around
 * the row Apple asks for, six rows per UI timer step. */

/* After Apple read string `property` of `row` from `model`. UI task. */
void list_observe(rv_extension_handle owner, void *model, uint32_t property,
                  uint32_t row);
/* Stops the preload of `model`, or of any list for NULL. */
void list_forget(rv_extension_handle owner, void *model);
