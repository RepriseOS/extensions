/* SPDX-License-Identifier: GPL-3.0-only */
/* Rewrites a database in memory in every arena from the smallest on. The smallest is
 * what the writer's own arrays need: sorting takes only what is left. */

#include "libsync/internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

enum { TITLE = 24, SPAN = 9000 }; /* Bytes per title in the arena, sizes above the smallest */

static struct file {
    uint8_t *data;
    long size, pos, room;
} files[2]; /* The library, the database being written */

static struct file *file(int fd)
{
    return &files[fd - 3];
}

int ls_open_r(const char *path)
{
    (void)path;
    files[1].pos = 0;
    return 4;
}

int ls_open_w(const char *path)
{
    (void)path;
    files[1].pos = files[1].size = 0;
    return 4;
}

long ls_read(int fd, void *data, long bytes)
{
    struct file *f = file(fd);

    if (bytes > f->size - f->pos) {
        bytes = f->size - f->pos;
    }
    memcpy(data, f->data + f->pos, bytes);
    f->pos += bytes;
    return bytes;
}

long ls_write(int fd, const void *data, long bytes)
{
    struct file *f = file(fd);

    assert(f->pos + bytes <= f->room);
    memcpy(f->data + f->pos, data, bytes);
    f->size = f->pos += bytes;
    return bytes;
}

long ls_seek(int fd, long offset)
{
    return file(fd)->pos = offset;
}

long ls_fsize(int fd)
{
    return file(fd)->size;
}

int ls_close(int fd)
{
    (void)fd;
    return 0;
}

int ls_remove(const char *path)
{
    (void)path;
    return 0;
}

int ls_rename(const char *from, const char *to)
{
    (void)from;
    (void)to;
    return 0;
}

int ls_absent(const char *path)
{
    (void)path;
    return 1;
}

int ls_ensure_directory(const char *path)
{
    (void)path;
    return 1;
}

void *ls_opendir(const char *path)
{
    (void)path;
    return NULL;
}

int ls_readdir(void *dir, struct ls_dirent *entry)
{
    (void)dir;
    (void)entry;
    return 0;
}

void ls_closedir(void *dir)
{
    (void)dir;
}

void ls_diagnostic(const char *format, ...)
{
    (void)format;
}

void ls_log_start(void)
{
}

int ls_log_flush(void)
{
    return 1;
}

void ls_status(enum ls_progress progress)
{
    (void)progress;
}

static size_t aligned(size_t bytes)
{
    return (bytes + 7) & ~(size_t)7;
}

static size_t needed; /* What the writer needs without sorting */

static int rewrite(uint8_t *arena, size_t capacity, uint32_t items, uint32_t longest)
{
    static const struct ls_opts options = {.root = "", .now = 1700000000};
    static struct ls_result result;
    uint8_t *window;

    memset(&ls_state, 0, sizeof(ls_state));
    memset(&result, 0, sizeof(result));
    ls_state.options = &options;
    ls_state.result = &result;
    ls_state.arena = arena;
    ls_state.capacity = capacity;
    ls_state.rows.fd = -1;

    NEW(window, WINDOW + ALIGNMENT - 1);
    ls_state.source.data = aligned_buffer(window);
    ls_state.source.fd = 3;
    ls_state.source.size = files[0].size;
    files[0].pos = 0;
    if (parse_db() < 0 || load_albums() < 0) {
        return -1;
    }
    ls_state.unsigned_db = 1;
    ls_state.tracks = ls_state.old_tracks;
    ls_state.track_count = ls_state.old_count;

    size_t rows = ls_state.track_count + 1;
    needed = ls_state.used + aligned(rows * sizeof(struct key)) + aligned(rows * 4) +
             aligned((items + 1) * sizeof(struct playlist_item)) + aligned(1024 * sizeof(struct fixup)) +
             aligned((ls_state.album_count + 1) * sizeof(uint8_t)) + ls_state.track_count * TITLE +
             aligned(4096 + ALIGNMENT - 1) + (longest > 120 ? aligned(longest) : 0);
    return build_db("");
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    uint32_t items = atoi(argv[2]), longest = atoi(argv[3]);
    size_t capacity = 16u << 20;
    uint8_t *arena = malloc(capacity), *expected;
    FILE *library = fopen(argv[1], "rb");
    long size;

    assert(arena && library && !fseek(library, 0, SEEK_END));
    files[0].size = ftell(library);
    files[0].data = malloc(files[0].size);
    rewind(library);
    assert(fread(files[0].data, 1, files[0].size, library) == (size_t)files[0].size);
    fclose(library);
    files[1].room = 2 * files[0].size + (1 << 20);
    files[1].data = malloc(files[1].room);

    assert(!rewrite(arena, capacity, items, longest));
    size = files[1].size;
    expected = malloc(size);
    memcpy(expected, files[1].data, size);

    size_t smallest = needed;
    for (size_t bytes = smallest; bytes < smallest + SPAN; bytes += bytes < smallest + 1024 ? 8 : 40) {
        if (rewrite(arena, bytes, items, longest) < 0) {
            printf("%u items of %u bytes: %zu bytes over the smallest arena: %s\n", items, longest,
                   bytes - smallest, ls_state.result->msg);
            return 1;
        }
        assert(files[1].size == size && !memcmp(files[1].data, expected, size));
    }
    assert(rewrite(arena, smallest - 8, items, longest) < 0);
    free(expected);
    free(files[0].data);
    free(files[1].data);
    free(arena);
    return 0;
}
