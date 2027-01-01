// SPDX-License-Identifier: GPL-3.0-only
#include "writes.h"

static void discard(struct writes *w, uint32_t at)
{
    for (w->count--; at < w->count; at++) {
        w->range[at] = w->range[at + 1];
    }
}

static void join_closest(struct writes *w)
{
    uint32_t best = 0, gap = UINT32_MAX;
    for (uint32_t i = 0; i + 1 < w->count; i++) {
        uint32_t space = w->range[i + 1].first - w->range[i].last;
        if (space < gap) {
            gap = space;
            best = i;
        }
    }
    w->range[best].last = w->range[best + 1].last;
    discard(w, best + 1);
}

void writes_add(struct writes *w, uint32_t first, uint32_t count)
{
    if (!count) {
        return;
    }
    uint32_t last = count - 1 > UINT32_MAX - first ? UINT32_MAX : first + count - 1;
    if (w->count == WRITE_RANGES) {
        join_closest(w);
    }
    uint32_t at = 0;
    while (at < w->count && w->range[at].last < first && first - w->range[at].last > 1) {
        at++;
    }
    if (at == w->count || (w->range[at].first > last && w->range[at].first - last > 1)) {
        for (uint32_t i = w->count++; i > at; i--) {
            w->range[i] = w->range[i - 1];
        }
        w->range[at].first = first;
        w->range[at].last = last;
        return;
    }
    if (first < w->range[at].first) {
        w->range[at].first = first;
    }
    if (last > w->range[at].last) {
        w->range[at].last = last;
    }
    while (at + 1 < w->count &&
           (w->range[at + 1].first <= w->range[at].last || w->range[at + 1].first - w->range[at].last == 1)) {
        if (w->range[at + 1].last > w->range[at].last) {
            w->range[at].last = w->range[at + 1].last;
        }
        discard(w, at + 1);
    }
}

int writes_touch(const struct writes *w, uint32_t first, uint32_t count)
{
    uint32_t low = 0, high = w->count;
    while (low < high) {
        uint32_t middle = (low + high) / 2;
        if (w->range[middle].last < first) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return count && low < w->count && (w->range[low].first <= first || w->range[low].first - first < count);
}

void writes_within(struct writes *to, const struct writes *from, uint32_t start, uint32_t scale)
{
    to->count = 0;
    for (uint32_t i = 0; i < from->count; i++) {
        uint32_t first = from->range[i].first, last = from->range[i].last;
        if (last < start) {
            continue;
        }
        first = first < start ? 0 : first - start;
        last -= start;
        if (first > UINT32_MAX / scale) {
            continue;
        }
        to->range[to->count].first = first * scale;
        to->range[to->count++].last = last >= UINT32_MAX / scale ? UINT32_MAX : last * scale + scale - 1;
    }
}

static uint32_t big(const uint8_t *p, unsigned bytes)
{
    uint32_t value = 0;
    while (bytes--) {
        value = value << 8 | *p++;
    }
    return value;
}

enum { CBW_COMMAND = 15 };

enum disk_command disk_command(const uint8_t *cbw, uint32_t *first, uint32_t *count)
{
    const uint8_t *c = cbw + CBW_COMMAND;
    *first = *count = 0;
    switch (c[0]) {
    case 0x0a: /* WRITE(6): a count of 0 is 256 blocks */
        *first = big(c + 1, 3) & 0x1fffff;
        *count = c[4] ? c[4] : 256;
        return DISK_WRITES;
    case 0x2a: /* WRITE(10) */
    case 0x2e: /* WRITE AND VERIFY(10) */
        *first = big(c + 2, 4);
        *count = big(c + 7, 2);
        return DISK_WRITES;
    case 0xaa: /* WRITE(12) */
        *first = big(c + 2, 4);
        *count = big(c + 6, 4);
        return DISK_WRITES;
    case 0x8a: /* WRITE(16) */
        if (big(c + 2, 4)) {
            return DISK_UNKNOWN;
        }
        *first = big(c + 6, 4);
        *count = big(c + 10, 4);
        return DISK_WRITES;
    case 0x00: /* TEST UNIT READY */
    case 0x03: /* REQUEST SENSE */
    case 0x12: /* INQUIRY */
    case 0x1a: /* MODE SENSE(6) */
    case 0x1b: /* START STOP UNIT */
    case 0x1e: /* PREVENT ALLOW MEDIUM REMOVAL */
    case 0x23: /* READ FORMAT CAPACITIES */
    case 0x25: /* READ CAPACITY(10) */
    case 0x28: /* READ(10) */
    case 0x2f: /* VERIFY(10) */
    case 0x35: /* SYNCHRONIZE CACHE(10) */
    case 0x5a: /* MODE SENSE(10) */
    case 0x88: /* READ(16) */
    case 0x9e: /* READ CAPACITY(16) */
    case 0xa0: /* REPORT LUNS */
    case 0xa8: /* READ(12) */
        return DISK_READS;
    default:
        return DISK_UNKNOWN;
    }
}
