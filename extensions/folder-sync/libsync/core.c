/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

void ls_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    uint8_t *b = base, temp[64];
    size_t start, end, root, child;

    if (n < 2 || size > sizeof(temp)) {
        return;
    }
    /* The tracks and playlist items of a library stand in order already. */
    for (start = 1; start < n && cmp(b + (start - 1) * size, b + start * size) < 0; ++start) {
    }
    if (start == n) {
        return;
    }
#define SWAP(x, y)                                    \
    do {                                              \
        memcpy(temp, b + (x) * size, size);           \
        memcpy(b + (x) * size, b + (y) * size, size); \
        memcpy(b + (y) * size, temp, size);           \
    } while (0)
    for (start = n / 2; start > 0;) {
        --start;
        for (root = start;;) {
            child = 2 * root + 1;
            if (child >= n) {
                break;
            }
            if (child + 1 < n && cmp(b + child * size, b + (child + 1) * size) < 0) {
                ++child;
            }
            if (cmp(b + root * size, b + child * size) >= 0) {
                break;
            }
            SWAP(root, child);
            root = child;
        }
    }

    for (end = n - 1; end > 0; --end) {
        SWAP(0, end);
        for (root = 0;;) {
            child = 2 * root + 1;
            if (child >= end) {
                break;
            }
            if (child + 1 < end && cmp(b + child * size, b + (child + 1) * size) < 0) {
                ++child;
            }
            if (cmp(b + root * size, b + child * size) >= 0) {
                break;
            }
            SWAP(root, child);
            root = child;
        }
    }
#undef SWAP
}

static int fits(size_t n)
{
    if (n > ls_state.capacity - ls_state.used - ls_state.scratch_used) {
        ls_state.failed_request = n;
        return 0;
    }
    if (ls_state.used + ls_state.scratch_used + n > ls_state.peak) {
        ls_state.peak = ls_state.used + ls_state.scratch_used + n;
    }

    return 1;
}

void *alloc_persistent(size_t n)
{
    void *p;

    n = (n + 7) & ~(size_t)7;
    if (!fits(n)) {
        return NULL;
    }

    p = ls_state.arena + ls_state.used;
    ls_state.used += n;
    return p;
}

void *alloc_scratch(size_t n)
{
    n = (n + 7) & ~(size_t)7;
    if (!fits(n)) {
        return NULL;
    }

    ls_state.scratch_used += n;
    return ls_state.arena + ls_state.capacity - ls_state.scratch_used;
}

int fail(const char *m)
{
    if (!ls_state.result->msg[0]) {
        LS_FORMAT(ls_state.result->msg, sizeof(ls_state.result->msg), "%s", m);
    }
    return -1;
}

int no_memory(void)
{
    ls_state.result->error = LS_NO_MEMORY;
    return fail("out of memory");
}

int stopped(void)
{
    return ls_state.options->stop && ls_state.options->stop();
}

int stop_sync(void)
{
    ls_state.result->error = LS_STOPPED;
    return fail("Stopped, a computer needs the disk");
}
