/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

/* The music's level in the OS's mixer, behind its buffer of 0.7 s. The volume, the
 * clicker and the sounds of games have levels of their own. */

/* The music goes silent at once. Does nothing while a game has lowered it. */
void fade_silence(void);
/* From the full level to silence, which stays until fade_end. Does nothing while a
 * game has lowered the music. */
void fade_fall(uint32_t ms);
/* The full level at once, whatever goes on. */
void fade_end(void);
