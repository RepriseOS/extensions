/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"
#include "rv_libc.h"

/* Window layout from Folder Sync's reader.h. OSOS read-ahead requires a
 * cache-line aligned destination, including when a record crosses a block. */
enum { WINDOW = 16384, ALIGNMENT = 32, READ_BLOCK = 4096, RETRY_BYTES = 256 };

struct reader {
    rv_extension_handle self;
    struct rv_file *file;
    unsigned length, base, valid;
    int buffered;
    char *detail;
    uint8_t storage[WINDOW + ALIGNMENT - 1];
};

int reader_open(struct reader *r, rv_extension_handle self, int buffered, char *detail);
void reader_close(struct reader *r);
const uint8_t *window_at(struct reader *r, unsigned pos, unsigned n, unsigned end);
