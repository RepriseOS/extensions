// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_SERVICE_H
#define FOLDER_SERVICE_H
#include "folders.h"

/* The service of the main module, for the import module. Used on the loading
 * task. */
struct sync_service {
    void (*status)(const char *text);
    void (*count)(uint32_t done, uint32_t songs);
    struct folders_watch *watch;
    /* Of folders_check. */
    struct folders *folders;
    const enum folders_state *state;
    uint32_t rules;
};
#endif
