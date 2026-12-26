/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef PLAYBACK_BAR_H
#define PLAYBACK_BAR_H

/* Now Playing's bar: playback, scrubbing and volume. It has the shape of the
 * selection bar's setting (list_rows.h), or the theme's own radius. */
void playback_bar_set(int choice);
/* Rounds the bar while there is a radius; the hooks go with the module. */
void playback_bar_follow(void);

#endif
