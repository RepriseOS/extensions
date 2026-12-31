// SPDX-License-Identifier: GPL-3.0-only
/* Host-only read-only database probe. The cache directory is private to this tool. */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include "catalog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <inttypes.h>

struct reader {
    int fd;
    uint64_t bytes;
};

static int fetch(void *ctx, uint32_t offset, void *out, uint32_t n)
{
    struct reader *r = ctx;
    r->bytes += n;
    return pread(r->fd, out, n, offset) != (ssize_t)n;
}

static int append(void *ctx, const void *p, uint32_t n)
{
    return fwrite(p, 1, n, ctx) != n;
}

static int identify(int fd, struct snapshot *s)
{
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > UINT32_MAX) {
        return -1;
    }
#ifdef __APPLE__
    struct timespec stamp = st.st_ctimespec;
#else
    struct timespec stamp = st.st_ctim;
#endif
    uint64_t generation[] = {st.st_dev, st.st_ino, stamp.tv_sec, stamp.tv_nsec};
    memcpy(s->generation, generation, sizeof generation);
    s->size = st.st_size;
    return 0;
}

struct report {
    struct cache_writer *writer;
    uint32_t rows, located, missing, resized, unreadable;
    int root;
};

/* Descend one component at a time so an intermediate symlink cannot escape. */
static void compare(struct report *r, const struct track *row)
{
    char path[PATH_BYTES];
    memcpy(path, row->path, strlen(row->path) + 1);
    char *start = path, *slash;
    int dir = r->root;
    while ((slash = strchr(start, '/'))) {
        *slash = 0;
        int next = openat(dir, start, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (dir != r->root) {
            close(dir);
        }
        if (next < 0) {
            r->unreadable++;
            return;
        }
        dir = next;
        start = slash + 1;
    }
    struct stat st;
    if (fstatat(dir, start, &st, AT_SYMLINK_NOFOLLOW)) {
        if (errno == ENOENT) {
            r->missing++;
        } else {
            r->unreadable++;
        }
    } else if (!S_ISREG(st.st_mode)) {
        r->unreadable++;
    } else if (st.st_size != row->size) {
        r->resized++;
    }
    if (dir != r->root) {
        close(dir);
    }
}

static int observe(void *ctx, const struct track *row)
{
    struct report *r = ctx;
    if (r->writer) {
        cache_record(r->writer, row);
    }
    r->rows++;
    if (row->path[0]) {
        r->located++;
        if (r->root >= 0) {
            compare(r, row);
        }
    }
    return 0;
}

static struct workspace work;

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: inspect iTunesDB private-cache-directory [media-root]\n");
        return 2;
    }
    struct reader db = {open(argv[1], O_RDONLY | O_NOFOLLOW), 0};
    struct snapshot before, after;
    if (identify(db.fd, &before)) {
        return 2;
    }
    int root = argc == 4 ? open(argv[3], O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : -1;
    if (argc == 4 && root < 0) {
        return 2;
    }
    int dir = open(argv[2], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    struct reader cache = {openat(dir, "catalog.fsi", O_RDONLY | O_NOFOLLOW | O_NONBLOCK), 0};
    struct snapshot stored;
    struct report report = {.root = root};
    int present = !identify(cache.fd, &stored);
    if (present && !memcmp(before.generation, stored.generation, 16)) {
        fprintf(stderr, "database and cache alias the same file\n");
        return 2;
    }
    int hit = present && cache_read((struct source){&cache, stored.size, fetch}, &work, before, observe,
                                    &report) == COMPLETE;
    if (cache.fd >= 0) {
        close(cache.fd);
    }
    int saved = 0;
    if (!hit) {
        struct cache_writer writer;
        report = (struct report){.root = root};
        char tmp[64];
        snprintf(tmp, sizeof tmp, ".catalog.%ld", (long)getpid());
        int fd = openat(dir, tmp, O_CREAT | O_EXCL | O_WRONLY, 0600);
        FILE *out = fd < 0 ? NULL : fdopen(fd, "wb");
        if (out) {
            cache_begin(&writer, before, out, append);
            report.writer = &writer;
        } else if (fd >= 0) {
            close(fd);
            unlinkat(dir, tmp, 0);
        }
        enum result result = catalog_read((struct source){&db, before.size, fetch}, &work, observe, &report);
        if (out) {
            int ok = result == COMPLETE && !cache_finish(&writer) && !fflush(out) && !fsync(fd);
            if (!fclose(out) && ok && !identify(db.fd, &after) && !memcmp(&before, &after, sizeof before) &&
                !renameat(dir, tmp, dir, "catalog.fsi")) {
                saved = 1;
            } else {
                unlinkat(dir, tmp, 0);
            }
        }
        if (result != COMPLETE) {
            fprintf(stderr, "database read failed (%d)\n", result);
            return 1;
        }
    }
    if (identify(db.fd, &after) || memcmp(&before, &after, sizeof before)) {
        return 1;
    }
    printf("cache=%s rows=%u located=%u missing=%u resized=%u unreadable=%u db_bytes=%" PRIu64
           " cache_bytes=%" PRIu64 " workspace=%zu\n",
           hit     ? "hit"
           : saved ? "built"
                   : "off",
           report.rows, report.located, report.missing, report.resized, report.unreadable, db.bytes,
           cache.bytes, sizeof work);
    return 0;
}
