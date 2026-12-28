/* SPDX-License-Identifier: GPL-3.0-only */

/* What only some looks and settings need is in modules of its own. One loads when a look
 * or a setting wants it first and stays until the iPod restarts: its hooks can be
 * running when they are unbound. Without memory for it the look goes without. On a hard
 * disk the ones a setting can ask for load with the extension, as the disk may sleep
 * then. */

#ifndef PARTS_H
#define PARTS_H
#include "services.h"

/* main's own table. Loading a part puts its functions in. */
extern struct main_service main_table;

/* The service of `module`, loaded now if it is `wanted`; NULL without it. */
const void *part(unsigned module, int wanted);
/* The service of `module`, loaded for as long as a screen is open. */
const void *part_borrow(unsigned module);
/* After that screen: the module goes unless something wanted it meanwhile. */
void part_return(unsigned module);
/* Why the last module that did not load did not. */
rv_text_id part_failure(void);
/* Whether a setting asks for a module that did not load. Its pane says why. */
int parts_missing(void);
/* Whether `folder` under /Reprise/ has a file: a list of them needs a module then. */
int folder_has_files(const char *folder);
/* At load: the modules that have to be there on a hard disk. */
void parts_load(void);
/* The Appearance menu opened and closed. While it is open every module that a setting
 * can ask for is there. The ones that no setting asked for go after it. */
void parts_opened(const struct rv_context *ctx);
void parts_closed(const struct rv_context *ctx);

/* 0 from the moment a computer asks for the disk. Disk mode begins once every file is
 * closed and holds the UI task until then. A read that ends meanwhile cannot close its
 * file, so none may start. */
int disk_ours(void);

/* Reads from the disk off the UI task and then calls `then` on it: what follows finds the
 * disk running. One at a time; NULL for none. 0 when the read could not start. */
int disk_wake(void (*then)(void));

/* The themed module, for a switch. */
const struct themed_service *themed_load(void);
/* The same once a switch asked for it. */
const struct themed_service *themed_part(void);

#endif
