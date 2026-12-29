/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <stdlib.h>
#include "recap.h"

#include "reader.h"
#include <assert.h>

static unsigned length, pos, opens, reads, seeks, live;
static int opened;
static uint8_t input[32 * 1024 * 1024];
static const char *fault;
#define HANDLE ((rv_extension_handle)input)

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

int(rv_file_open)(rv_extension_handle self, const char *path, enum rv_file_mode mode,
                  struct rv_file **file)
{
    assert(mode == RV_FILE_READ && self == HANDLE && !strcmp(path, "/iPod_Control/iTunes/iTunesDB") && !opened);
    opens++;
    assert(opens <= 2);
    *file = NULL;
    if (inject("open-error") || (opens == 1 && inject("open-once")))
        return RV_NOT_FOUND;
    opened = 1;
    pos = 0;
    *file = (struct rv_file *)input;
    return RV_OK;
}

int(rv_file_size)(rv_extension_handle self, struct rv_file *file, uint32_t *bytes)
{
    assert(self == HANDLE && opened && (uint8_t *)file == input);
    if (inject("size-error"))
        return RV_NOT_FOUND;
    *bytes = length;
    return RV_OK;
}

void(rv_file_close)(rv_extension_handle self, struct rv_file *file)
{
    assert(self == HANDLE && opened && (uint8_t *)file == input);
    opened = 0;
}

int(rv_file_seek)(rv_extension_handle self, struct rv_file *file, uint32_t offset)
{
    assert(self == HANDLE && opened && (uint8_t *)file == input);
    assert(offset % READ_BLOCK == 0 && offset != pos);
    seeks++;
    if (inject("seek-error") || (opens == 1 && inject("seek-once")))
        return RV_NOT_FOUND;
    pos = offset < length ? offset : length;
    return RV_OK;
}

int(rv_file_read)(rv_extension_handle self, struct rv_file *file, void *dst,
                  uint32_t bytes, uint32_t *got)
{
    assert(self == HANDLE && opened && (uint8_t *)file == input && bytes);
    assert(opens == 1 || bytes <= RETRY_BYTES);
    assert(bytes <= RETRY_BYTES || (uintptr_t)dst % ALIGNMENT == 0);
    reads++;
    *got = 0;
    if (inject("read-error") || (reads == 3 && inject("read-once")))
        return RV_NOT_FOUND;
    if (inject("zero") || (reads == 2 && inject("zero-once")))
        return RV_OK;
    if (inject("partial") && bytes > 501)
        bytes = 501;
    if (inject("eof") && bytes > 1)
        bytes--;
    /* A read at the end of the file is short. */
    if (bytes > length - pos)
        bytes = length - pos;
    memcpy(dst, input + pos, bytes);
    if (reads == 1 && inject("bad-header-once") && bytes)
        *(uint8_t *)dst = 0;
    if (reads == 1 && inject("bad-track-once") && bytes > 432)
        ((uint8_t *)dst)[432] = 0;
    if (inject("eof"))
        return RV_OK;
    pos += bytes;
    *got = bytes;
    return RV_OK;
}

int main(int argc, char **argv)
{
    fault = argc > 1 ? argv[1] : "";
    length = fread(input, 1, sizeof input, stdin);
    assert(!ferror(stdin) && length < sizeof input);
    struct library db = {.self = HANDLE};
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
