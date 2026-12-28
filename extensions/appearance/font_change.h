/* SPDX-License-Identifier: GPL-3.0-only */

/* A font change behind the progress page: the disk wakes off the UI task, then the
 * switch module's steps run with time for the screen between them. */

#ifndef FONT_CHANGE_H
#define FONT_CHANGE_H

/* The fonts of fonts_wanted. The page is open. `load` returns the switch module's
 * table, NULL without the memory for what the change needs. `done` follows with
 * whether the fonts are there; `loaded` is 0 when `load` was not. */
struct switch_service;
void font_change_start(const struct switch_service *(*load)(void),
                       void (*done)(int loaded, int drawn));
int font_change_runs(void);
/* Before the extension unloads: no more steps. Returns whether a change ran, whose
 * letters the caller builds with fonts(NULL). */
int font_change_stop(void);

#endif
