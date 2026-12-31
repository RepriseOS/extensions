// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_DEVICE_H
#define FOLDER_DEVICE_H
#include "rv_api.h"
#include "catalog.h"

struct device_catalog {
    struct workspace work;
    unsigned char output[4096];
};

/* Pass NULL for generation when the caller cannot identify a stable snapshot.
 * restart discards all provisional visits before a failed cache read is retried.
 * Returning nonzero from visit cancels without retry. */
enum result device_catalog_read(rv_extension_handle owner, struct device_catalog *scratch,
                                const unsigned char generation[32], visit_track visit,
                                void (*restart)(void *), void *ctx, int *hit);
#endif
