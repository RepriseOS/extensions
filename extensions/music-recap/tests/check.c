/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <stdlib.h>
#include "recap.h"

#include "reader.h"
#include "osos-2.0.5.h"
#include <assert.h>

static unsigned length, pos, opens, reads, seeks, live;
static int opened;
static uint8_t input[32 * 1024 * 1024];
static const char *fault;

static int inject(const char *name)
{
    return !strcmp(fault, name);
}

void *scan_alloc(unsigned n)
{
    if (inject("oom") || (live && inject("pool-oom")))
        return NULL;
    void *p = malloc(n);
    assert(p);
    live++;
    return p;
}

void scan_free(void *p)
{
    assert(live && p);
    live--;
    free(p);
}

int File_OpenLegacyPath(void *path, uint32_t fork, int mode, void **file)
{
    assert(path && fork == 0x64617461 && mode == 1 && !opened);
    opens++;
    assert(opens <= 2);
    if (inject("open-error") || (opens == 1 && inject("open-once")))
        return -43;
    opened = 1;
    pos = 0;
    *file = input;
    return 0;
}

int File_GetLegacyHandleSize(void *file, uint32_t *bytes)
{
    assert(opened && file == input);
    if (inject("size-error"))
        return -50;
    *bytes = length;
    return 0;
}

int File_CloseLegacyHandle(void *file)
{
    assert(opened && file == input);
    opened = 0;
    return 0;
}

int File_SeekLegacyHandle64(void *file, int64_t offset, int whence)
{
    assert(opened && file == input && !whence && offset >= 0 && offset <= length);
    assert(offset % READ_BLOCK == 0 && offset != pos);
    seeks++;
    if (inject("seek-error") || (opens == 1 && inject("seek-once")))
        return -36;
    pos = offset;
    return 0;
}

int File_ReadLegacyHandle(void *file, void *dst, uint32_t bytes, uint32_t flags,
                          uint32_t *got)
{
    assert(opened && file == input && !flags && bytes && bytes <= length - pos);
    assert(opens == 1 || bytes <= RETRY_BYTES);
    assert(bytes <= RETRY_BYTES || (uintptr_t)dst % ALIGNMENT == 0);
    reads++;
    *got = 0;
    if (inject("read-error") || (reads == 3 && inject("read-once")))
        return -36;
    if (inject("zero") || (reads == 2 && inject("zero-once")))
        return 0;
    if (inject("partial") && bytes > 501)
        bytes = 501;
    if (inject("eof") && bytes > 1) {
        *got = bytes - 1;
        return -39;
    }
    memcpy(dst, input + pos, bytes);
    if (reads == 1 && inject("bad-header-once"))
        *(uint8_t *)dst = 0;
    if (reads == 1 && inject("bad-track-once") && bytes > 432)
        ((uint8_t *)dst)[432] = 0;
    pos += bytes;
    *got = bytes;
    return pos == length ? -39 : 0;
}

int main(int argc, char **argv)
{
    fault = argc > 1 ? argv[1] : "";
    length = fread(input, 1, sizeof input, stdin);
    assert(!ferror(stdin) && length < sizeof input);
    struct library db = {0};
    struct recap r;
    enum scan_result status;
    do {
        status = scan_step(&db, &r, (struct recap_date){2026, 12, 15});
        if (status == SCAN_RETRY)
            assert(!live && !opened && !db.scan && opens == 1);
        if (inject("cancel") && status == SCAN_MORE) {
            scan_close(&db);
            break;
        }
    } while (status == SCAN_MORE || status == SCAN_RETRY);
    assert(!live && !opened && !db.scan);
    if (argc > 1)
        fprintf(stderr, "opens=%u reads=%u seeks=%u\n", opens, reads, seeks);
    if (inject("cancel")) {
        assert(status == SCAN_MORE);
        return 0;
    }
    if (status == SCAN_FAILED) {
        fprintf(stderr, "%s %s\n", db.error, db.detail);
        return 1;
    }
    assert(r.count >= 1 && r.count <= MAX_PAGES);
    for (int i = 0; i < r.count; ++i) {
        struct story *p = r.pages + i;
        printf("%llu %s | %s | %s | %s\n", (unsigned long long)p->dbid, p->heading,
               p->headline, p->line1, p->line2);
        if (!p->size)
            for (int j = 0; j < 5; ++j)
                printf("  %s %s\n", r.names[j], r.counts[j]);
    }
    return 0;
}
