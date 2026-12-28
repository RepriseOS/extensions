/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* What the import shows on the progress screen: the service of the main
 * module. Called on the loading task. */
struct sync_progress {
    void (*status)(const char *text);
    void (*count)(int count, int maximum, int is_artwork);
};
