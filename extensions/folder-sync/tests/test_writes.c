// SPDX-License-Identifier: GPL-3.0-only
#include "writes.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCKS = 4096 };

static void valid(const struct writes *w)
{
    assert(w->count <= WRITE_RANGES);
    for (uint32_t i = 0; i < w->count; i++) {
        assert(w->range[i].first <= w->range[i].last);
        assert(!i || w->range[i].first - w->range[i - 1].last > 1);
    }
}

static void random_writes(unsigned seed, unsigned adds)
{
    static unsigned char written[BLOCKS];
    struct writes w = {0};
    memset(written, 0, sizeof written);
    srand(seed);
    for (unsigned n = 0; n < adds; n++) {
        uint32_t count = (uint32_t)rand() % 9, first = (uint32_t)rand() % (BLOCKS - 9);
        writes_add(&w, first, count);
        memset(written + first, 1, count);
        valid(&w);
    }
    for (uint32_t i = 0; i < BLOCKS; i++) {
        assert(!written[i] || writes_touch(&w, i, 1));
    }
    /* A set that never filled up is exact. */
    for (uint32_t i = 0; adds < WRITE_RANGES && i < BLOCKS; i++) {
        assert(writes_touch(&w, i, 1) == written[i]);
        uint32_t count = i % 13 < BLOCKS - i ? i % 13 : BLOCKS - i;
        assert(writes_touch(&w, i, count) == (count && memchr(written + i, 1, count)));
    }
}

static void command(const char *bytes, enum disk_command kind, uint32_t first, uint32_t count)
{
    uint8_t cbw[31] = "USBC";
    uint32_t at, n;
    memcpy(cbw + 15, bytes, 16);
    assert(disk_command(cbw, &at, &n) == kind && at == first && n == count);
}

int main(void)
{
    for (unsigned seed = 0; seed < 300; seed++) {
        random_writes(seed, seed);
        random_writes(seed, 2000);
    }
    struct writes w = {0};
    writes_add(&w, UINT32_MAX - 1, 9);
    writes_add(&w, 0, 1);
    valid(&w);
    assert(w.count == 2 && writes_touch(&w, UINT32_MAX, 1) && !writes_touch(&w, 1, 5));
    struct writes inside;
    w.count = 0;
    writes_add(&w, 2, 1);
    writes_add(&w, 90, 20);
    writes_add(&w, 200, 1);
    writes_add(&w, UINT32_MAX - 1, 2);
    writes_within(&inside, &w, 100, 8);
    assert(inside.count == 2 && inside.range[0].first == 0 && inside.range[0].last == 79);
    assert(inside.range[1].first == 800 && inside.range[1].last == 807);
    writes_within(&inside, &w, 100, 1);
    assert(inside.count == 3 && inside.range[2].last == UINT32_MAX - 100);
    command("\x2a\0\x00\x01\x02\x03\0\x01\x04\0\0\0\0\0\0", DISK_WRITES, 0x10203, 0x104);
    command("\xaa\0\x00\x01\x02\x03\0\0\x01\x04\0\0\0\0\0", DISK_WRITES, 0x10203, 0x104);
    command("\x8a\0\0\0\0\0\x00\x01\x02\x03\0\0\x01\x04\0", DISK_WRITES, 0x10203, 0x104);
    command("\x8a\0\0\0\0\1\x00\x01\x02\x03\0\0\x01\x04\0", DISK_UNKNOWN, 0, 0);
    command("\x0a\xe1\x02\x03\0\0\0\0\0\0\0\0\0\0\0", DISK_WRITES, 0x10203, 256);
    command("\x28\0\x00\x01\x02\x03\0\x01\x04\0\0\0\0\0\0", DISK_READS, 0, 0);
    command("\x42\0\0\0\0\0\0\0\x18\0\0\0\0\0\0", DISK_UNKNOWN, 0, 0);
    command("\xc6\0\0\0\0\0\0\0\0\0\0\0\0\0\0", DISK_UNKNOWN, 0, 0);
    puts("Disk write ranges passed");
}
