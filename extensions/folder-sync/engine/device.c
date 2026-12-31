// SPDX-License-Identifier: GPL-3.0-only
#include "device.h"
#include "rv_libc.h"

static const char index_name[] = "catalog.fsi";

struct input {
    rv_extension_handle owner;
    struct rv_file *file;
    uint32_t position;
};

static int read_block(void *ctx, uint32_t offset, void *out, uint32_t n)
{
    struct input *in = ctx;
    uint32_t got = 0;
    if (offset != in->position && rv_file_seek(in->owner, in->file, offset) != RV_OK) {
        return 1;
    }
    if (rv_file_read(in->owner, in->file, out, n, &got) != RV_OK || got != n) {
        return 1;
    }
    in->position = offset + n;
    return 0;
}

struct output {
    rv_extension_handle owner;
    struct rv_file *file;
    struct device_catalog *scratch;
    uint32_t used;
    struct cache_writer writer;
    visit_track visit;
    void *ctx;
};

static int flush(struct output *out)
{
    if (out->used && rv_file_write(out->owner, out->file, out->scratch->output, out->used) != RV_OK) {
        return 1;
    }
    out->used = 0;
    return 0;
}

static int append(void *ctx, const void *data, uint32_t n)
{
    struct output *out = ctx;
    const unsigned char *p = data;
    while (n) {
        uint32_t room = sizeof out->scratch->output - out->used;
        uint32_t take = n < room ? n : room;
        memcpy(out->scratch->output + out->used, p, take);
        out->used += take;
        p += take;
        n -= take;
        if (out->used == sizeof out->scratch->output && flush(out)) {
            return 1;
        }
    }
    return 0;
}

static int collect(void *ctx, const struct track *row)
{
    struct output *out = ctx;
    if (out->file) {
        cache_record(&out->writer, row);
    }
    return out->visit(out->ctx, row);
}

enum result device_catalog_read(rv_extension_handle owner, struct device_catalog *scratch,
                                const unsigned char generation[32], visit_track visit,
                                void (*restart)(void *), void *ctx, int *hit)
{
    *hit = 0;
    struct input db = {.owner = owner};
    if (rv_file_open_path(owner, "/iPod_Control/iTunes/iTunesDB", &db.file) != RV_OK) {
        return IO_ERROR;
    }
    struct snapshot key = {0};
    if (rv_file_size(owner, db.file, &key.size) != RV_OK) {
        rv_file_close(owner, db.file);
        return IO_ERROR;
    }
    struct output out = {.owner = owner, .scratch = scratch, .visit = visit, .ctx = ctx};
    int enabled = generation && restart;
#ifdef rv_cache_open
    /* rv.mk guards optional imports when targeting an older core. */
    enabled = enabled && rv_cache_open && rv_cache_delete;
#endif
    if (enabled) {
        memcpy(key.generation, generation, sizeof key.generation);
        struct input cache = {.owner = owner};
        if ((rv_cache_open)(owner, index_name, RV_FILE_READ, &cache.file) == RV_OK) {
            uint32_t size = 0;
            enum result result = IO_ERROR;
            if (rv_file_size(owner, cache.file, &size) == RV_OK) {
                result =
                    cache_read((struct source){&cache, size, read_block}, &scratch->work, key, visit, ctx);
            }
            rv_file_close(owner, cache.file);
            if (result == COMPLETE || result == STOPPED) {
                *hit = result == COMPLETE;
                rv_file_close(owner, db.file);
                return result;
            }
            restart(ctx);
        }
        /* The SDK opens without truncation. A partial replacement has no valid footer. */
        (rv_cache_delete)(owner, index_name);
        if ((rv_cache_open)(owner, index_name, RV_FILE_WRITE, &out.file) == RV_OK) {
            cache_begin(&out.writer, key, &out, append);
        } else {
            out.file = NULL;
        }
    }
    enum result result =
        catalog_read((struct source){&db, key.size, read_block}, &scratch->work, collect, &out);
    rv_file_close(owner, db.file);
    if (out.file) {
        int ok = result == COMPLETE && !cache_finish(&out.writer) && !flush(&out);
        rv_file_close(owner, out.file);
        if (!ok) {
            (rv_cache_delete)(owner, index_name);
        }
    }
    return result;
}
