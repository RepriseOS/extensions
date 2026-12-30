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
    KEY_AUDIO,
    KEY_FRAME_TIME,
    KEY_DELAY,
    KEY_DURATION,
    KEY_DATA,
    KEY_LOCATION,
    KEY_COUNTDOWN,
};

struct metrics {
    uint32_t time, fps, max_us, cpu, mhz, free, block, extensions;
    uint32_t fill, capacity, underruns, requests, boost, governor, rate;
};

enum { CAP_IDLE, CAP_WAIT, CAP_RUNNING, CAP_DONE };

enum { BOTH, CPU_ONLY, AUDIO_ONLY };

enum { IN_MEMORY, SAVED, SAVE_FAILED };

struct record_options {
    uint32_t delay, duration, data, disk, countdown;
};

struct capture {
    uint32_t state, samples, levels[4], minimum, drops, boosted;
};

enum { RECORD_PAGE_BYTES = 4096 };

struct tool_service {
    /* UI task after module load and setting changes. */
    void (*changed)(int booting);
    void (*watch)(void);
    void (*record)(const struct record_options *options);
    const volatile struct metrics *metrics;
    const volatile struct capture *capture;
    const int *save_status;
    void (*report)(int width, int height);
    unsigned (*page)(unsigned page, char *out, unsigned capacity, uint32_t *generation,
                     int *last);
};

#endif
