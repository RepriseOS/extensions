/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "glow.h"
#include <stdint.h>

/* Lets the glow that was painted on `picture` show through the reflections of the
 * covers from here on. The firmware fades them to `background`. */
void reflection_begin(const uint16_t *picture, const struct glow_shape *shape,
                      uint16_t background, const uint8_t peak[3]);
void reflection_end(void);
/* Binds or unbinds the hooks. */
void reflection_follow(int wanted);
