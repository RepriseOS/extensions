/* SPDX-License-Identifier: GPL-3.0-only */

/* What the modules share. main holds the settings and the menus. A tool's
 * module loads with its switch and stays until the iPod restarts: its hooks
 * also run on other tasks than the UI's. */

#ifndef TOOLS_H
#define TOOLS_H

#include "rv_api.h"

/* In the manifest's order. */
enum { MODULE_OVERLAY = 1, MODULE_USB };

enum {
    KEY_FLUSH = 1, /* the FLUSH sequence number */
    KEY_DISK_MODE, /* 1 lets a computer mount the iPod */
    KEY_DEBUGGING, /* 0 leaves USB to Apple: no request answered, disk mode allowed */
    KEY_OVERLAY,
    KEY_PERFORMANCE,
    KEY_MEMORY,
};

/* A tool module's service. UI task, after its module has loaded and after a
 * change of its settings. `booting` is 1 while the extensions start. */
struct tool_service {
    void (*changed)(int booting);
};

#endif
