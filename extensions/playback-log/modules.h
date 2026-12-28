/* SPDX-License-Identifier: GPL-3.0-only */

/* What the two modules share. `main` holds everything but the import of the config
 * file of an earlier version, which is `import`. */

#ifndef PLAYBACK_LOG_MODULES_H
#define PLAYBACK_LOG_MODULES_H

/* Their order in the manifest. */
enum { MODULE_MAIN, MODULE_IMPORT };

enum {
    KEY_ENABLED = 1,
    KEY_FORMAT,
    KEY_COLUMNS,
    KEY_ORDER,
    KEY_PODCASTS,
    KEY_AUDIOBOOKS,
    KEY_FILE_TYPE,
};

/* Format values; the outputs are the value plus one. */
enum { FORMAT_SCROBBLER, FORMAT_DETAILED, FORMAT_BOTH };

struct import_service {
    void (*run)(void);
};

#endif
