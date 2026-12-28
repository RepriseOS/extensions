/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* The Arcade engine, an eApp stored in this extension (arcade/). Every cart
 * starts it, so both the program and its manifest come from here. */

#include <stdint.h>

#include "rv_api.h"

/* Reads the manifest for the cart listed as `id` into Apple's `out_manifest`,
 * as GameManifest_ReadWithOptionalSignature does from a file; 0 on failure. */
int arcade_read_manifest(rv_extension_handle self, const char *id, void *out_manifest);

/* Reads the program into `buffer` and sets its size; 0 on failure. */
int arcade_read_program(rv_extension_handle self, void *buffer, uint32_t capacity,
                        uint32_t *out_bytes);
