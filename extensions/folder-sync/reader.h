/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FOLDER_SYNC_READER_H_INCLUDED
#define FOLDER_SYNC_READER_H_INCLUDED

#include "libsync.h"
#if defined(__arm__)
#include "osos-2.0.5.h"
#include "port.h"
#include "rv_libc.h"
#include "rv_system.h"
#else
#include <string.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* OSOS read-ahead requires a cache-line aligned destination. A returned
 * window is valid only until the next access to this reader. */
enum {
    WINDOW = 16384,
    ALIGNMENT = 32,
    READ_BLOCK = 4096,
    RETRY_BYTES = 256,
};

struct reader {
    int fd;
    uint32_t size;
    uint32_t base;
    uint32_t valid;
    uint8_t *data;
};

static inline uint8_t *aligned_buffer(void *storage)
{
    uintptr_t mask = ALIGNMENT - 1;
    return (uint8_t *)(((uintptr_t)storage + mask) & ~mask);
}

static inline int flush_for_readback(void)
{
#if defined(__arm__)
    int result = sync_flush();

    rv_task_sleep(1);
    return result;
#else
    return 0;
#endif
}

static inline const uint8_t *window_at(struct reader *r, uint32_t pos, uint32_t n)
{
    if (pos > r->size || n > r->size - pos || n > WINDOW) {
        return NULL;
    }
    if (pos < r->base || pos + n > r->base + r->valid) {
        uint32_t base = pos - pos % READ_BLOCK;
        uint32_t len;
        int sequential;

        if (pos - base + n > WINDOW) {
            base = pos;
        }
        len = r->size - base;
        if (len > WINDOW) {
            len = WINDOW;
        }
        sequential = r->valid && base == r->base + r->valid;
        r->valid = 0;
        if (!sequential && ls_seek(r->fd, base) != (long)base) {
            return NULL;
        }
        if (ls_read(r->fd, r->data, len) != (long)len) {
            return NULL;
        }

        r->base = base;
        r->valid = len;
    }
    return r->data + (pos - r->base);
}

static inline int read_range(struct reader *r, uint32_t pos, void *dest, uint32_t n)
{
    uint8_t *out = dest;

    while (n) {
        const uint8_t *p = window_at(r, pos, 1);
        uint32_t part;

        if (p == NULL) {
            return 0;
        }

        part = r->base + r->valid - pos;
        if (part > n) {
            part = n;
        }
        memcpy(out, p, part);
        out += part;
        pos += part;
        n -= part;
    }

    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_READER_H_INCLUDED */
