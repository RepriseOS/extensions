// SPDX-License-Identifier: GPL-3.0-only
/* Simulate the RVX non-truncating cache and fail operations at record boundaries. */
#include "device.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct rv_file {
    unsigned char data[65536];
    uint32_t size, position, reads;
    int open;
};
static struct rv_file library, index_file;
static struct device_catalog scratch;
static int no_space, unavailable, fail_db, fail_cache, cancel;
static unsigned rows, retries;

static int acquire(struct rv_file *f, struct rv_file **handle)
{
    assert(!f->open);
    f->open = 1;
    f->position = 0;
    *handle = f;
    return RV_OK;
}

int rv_file_open_path(rv_extension_handle owner, const char *path, struct rv_file **out)
{
    assert(!owner && !strcmp(path, "/iPod_Control/iTunes/iTunesDB"));
    return acquire(&library, out);
}

int rv_cache_open(rv_extension_handle owner, const char *name, enum rv_file_mode mode, struct rv_file **out)
{
    assert(!owner && !strcmp(name, "catalog.fsi"));
    if (unavailable || (mode == RV_FILE_READ && !index_file.size)) {
        return RV_NOT_FOUND;
    }
    return acquire(&index_file, out);
}

int rv_cache_delete(rv_extension_handle owner, const char *name)
{
    assert(!owner && !strcmp(name, "catalog.fsi") && !index_file.open);
    if (unavailable) {
        return RV_NOT_FOUND;
    }
    index_file.size = 0;
    return RV_OK;
}

int rv_file_read(rv_extension_handle owner, struct rv_file *f, void *out, uint32_t n, uint32_t *got)
{
    assert(!owner && f->open && n <= f->size - f->position);
    f->reads++;
    if (f == &library && fail_db && f->position) {
        return RV_NOT_FOUND;
    }
    if (f == &index_file && fail_cache) {
        n--;
    }
    memcpy(out, f->data + f->position, n);
    f->position += n;
    *got = n;
    return RV_OK;
}

int rv_file_write(rv_extension_handle owner, struct rv_file *f, const void *data, uint32_t n)
{
    assert(!owner && f == &index_file && f->open && n <= sizeof f->data - f->position);
    if (no_space) {
        return RV_NOT_FOUND;
    }
    memcpy(f->data + f->position, data, n);
    f->position += n;
    if (f->position > f->size) {
        f->size = f->position;
    }
    return RV_OK;
}

int rv_file_seek(rv_extension_handle owner, struct rv_file *f, uint32_t offset)
{
    assert(!owner && f->open && offset <= f->size);
    f->position = offset;
    return RV_OK;
}

void rv_file_close(rv_extension_handle owner, struct rv_file *f)
{
    assert(!owner && f->open);
    f->open = 0;
}

int rv_file_size(rv_extension_handle owner, struct rv_file *f, uint32_t *size)
{
    assert(!owner && f->open);
    *size = f->size;
    return RV_OK;
}

static int visit(void *ctx, const struct track *row)
{
    assert(!ctx && row->id == rows + 1 && row->modified == 123 && row->size == 5);
    assert(!strcmp(row->path, rows ? "Music/two.mp3" : "Music/🎼 café.m4a"));
    rows++;
    return cancel;
}

static void restart(void *ctx)
{
    assert(!ctx);
    rows = 0;
    retries++;
}

static void check(const unsigned char *key, enum result expected, int cached, unsigned resets)
{
    rows = retries = library.reads = 0;
    int hit = -1;
    assert(device_catalog_read(NULL, &scratch, key, visit, restart, NULL, &hit) == expected);
    assert(!library.open && !index_file.open && hit == cached && retries == resets);
    if (expected == COMPLETE) {
        assert(rows == 2 && (library.reads == 0) == cached);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *db = fopen(argv[1], "rb");
    assert(db);
    library.size = fread(library.data, 1, sizeof library.data, db);
    assert(feof(db) && library.size > BLOCK_BYTES);
    fclose(db);
    unsigned char key[32] = {1};
    check(key, COMPLETE, 0, 0);
    check(key, COMPLETE, 1, 0);
    cancel = 1;
    check(key, STOPPED, 0, 0);
    assert(!library.reads);
    cancel = 0;
    index_file.data[index_file.size - 1] ^= 1;
    check(key, COMPLETE, 0, 1);
    check(key, COMPLETE, 1, 0);
    fail_cache = 1;
    check(key, COMPLETE, 0, 1);
    fail_cache = 0;
    key[0]++;
    check(key, COMPLETE, 0, 1);
    check(NULL, COMPLETE, 0, 0);
    check(key, COMPLETE, 1, 0);
    index_file.size = 0;
    fail_db = 1;
    check(key, IO_ERROR, 0, 0);
    assert(!index_file.size);
    fail_db = 0;
    cancel = 1;
    check(key, STOPPED, 0, 0);
    assert(!index_file.size);
    cancel = 0;
    no_space = 1;
    check(key, COMPLETE, 0, 0);
    assert(!index_file.size);
    no_space = 0;
    unavailable = 1;
    check(key, COMPLETE, 0, 0);
    assert(!index_file.size);
    puts("Device cache rollback, cancellation and I/O failure checks passed");
}
