// SPDX-License-Identifier: GPL-3.0-only
/* test_sync ROOT: one import of a folder on this computer. The environment
 * names the files and the steps that fail. */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "codec.h"
#include "files.h"
#include "osos-2.0.5.h"
#include "song.h"
#include "sync.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

static const char *root;
static uint32_t calls, fail_at, memory, peak, limit = 64u << 20;
static int open_files;

static int named(const char *variable, const char *path)
{
    const char *value = getenv(variable);
    return value && strstr(path, value);
}

/* Every call that can fail counts, and one of them does. */
static int fails(void)
{
    return ++calls == fail_at;
}

static const char *on_disk(const char *path)
{
    static char full[2][5000];
    static int turn;
    turn ^= 1;
    snprintf(full[turn], sizeof full[turn], "%s/%s", root, path + (*path == '/'));
    return full[turn];
}

/* ---- Memory ---- */

static void *get(void *handle, uint32_t bytes)
{
    (void)handle;
    if (fails() || bytes > limit - memory) {
        return NULL;
    }
    uint32_t *p = NULL;
    assert(!posix_memalign((void **)&p, 32, bytes + 32));
    p[0] = bytes;
    memory += bytes;
    peak = memory > peak ? memory : peak;
    memset(p + 8, 0xa5, bytes);
    return p + 8;
}

static void release(void *handle, void *memory_of)
{
    (void)handle;
    uint32_t *p = (uint32_t *)memory_of - 8;
    memory -= p[0];
    free(p);
}

/* ---- The library ---- */

const char *const library_paths[LIBRARY_FILES] = {
    [FILE_LIBRARY] = "/iPod_Control/iTunes/iTunesDB",
    [FILE_NEW] = "/iPod_Control/iTunes/iTunesDB.rfs-new",
    [FILE_OLD] = "/iPod_Control/iTunes/iTunesDB.rfs-old",
    [FILE_PLAYS] = "/iPod_Control/iTunes/Play Counts",
    [FILE_PENDING] = "/iPod_Control/iTunes/Play Counts.rfs-pending",
    [FILE_ROWS] = "/iPod_Control/iTunes/iTunesDB.rfs-rows",
};

static enum opened open_file(struct disk_file *f, const char *path, int flags)
{
    f->handle = NULL;
    if (fails() || named("FAIL_OPEN", path)) {
        return OPEN_FAILED;
    }
    int fd = open(on_disk(path), flags, 0600);
    if (fd < 0) {
        return errno == ENOENT ? OPEN_MISSING : OPEN_FAILED;
    }
    struct stat s;
    assert(!fstat(fd, &s));
    *f = (struct disk_file){.handle = (void *)(intptr_t)(fd + 1), .size = (uint32_t)s.st_size};
    open_files++;
    return OPENED;
}

enum opened disk_open(struct disk_file *f, const char *path)
{
    return open_file(f, path, O_RDONLY);
}

enum opened disk_create(struct disk_file *f, const char *path)
{
    return open_file(f, path, O_CREAT | O_EXCL | O_RDWR);
}

void disk_close(struct disk_file *f)
{
    if (f->handle) {
        close((int)(intptr_t)f->handle - 1);
        open_files--;
        f->handle = NULL;
    }
}

static int read_disk(void *handle, uint32_t at, void *out, uint32_t n)
{
    struct disk_file *f = handle;
    return fails() || pread((int)(intptr_t)f->handle - 1, out, n, at) != (ssize_t)n;
}

static int write_disk(void *handle, uint32_t at, const void *data, uint32_t n)
{
    struct disk_file *f = handle;
    assert(at <= f->size);
    f->size = at + n > f->size ? at + n : f->size;
    if (fails()) {
        return 1;
    }
    if (getenv("CORRUPT") && n > 5000) {
        char *copy = malloc(n);
        memcpy(copy, data, n);
        copy[5000] ^= 64;
        int bad = pwrite((int)(intptr_t)f->handle - 1, copy, n, at) != (ssize_t)n;
        free(copy);
        return bad;
    }
    return pwrite((int)(intptr_t)f->handle - 1, data, n, at) != (ssize_t)n;
}

struct source disk_source(struct disk_file *f)
{
    return (struct source){f, f->size, read_disk};
}

struct file_out disk_out(struct disk_file *f)
{
    return (struct file_out){f, write_disk};
}

enum opened disk_there(const char *path)
{
    return fails() ? OPEN_FAILED : access(on_disk(path), F_OK) ? OPEN_MISSING : OPENED;
}

int disk_rename(const char *from, const char *to)
{
    if (fails() || named("FAIL_RENAME", from)) {
        return 1;
    }
    assert(access(on_disk(to), F_OK));
    return rename(on_disk(from), on_disk(to));
}

int disk_delete(const char *path)
{
    return fails() || unlink(on_disk(path));
}

int disk_folder(const char *path)
{
    return fails() || (mkdir(on_disk(path), 0700) && errno != EEXIST);
}

void disk_settle(void)
{
}

static int list_library(void *handle, uint32_t *present)
{
    (void)handle;
    *present = 0;
    for (int i = 0; i < LIBRARY_FILES; i++) {
        *present |= (uint32_t)!access(on_disk(library_paths[i]), F_OK) << i;
    }
    return fails();
}

static int move(void *handle, enum library_file from, enum library_file to)
{
    (void)handle;
    return fails() || (getenv("FAIL_SWAP") && from == FILE_NEW) ||
           rename(on_disk(library_paths[from]), on_disk(library_paths[to]));
}

static int delete(void *handle, enum library_file file)
{
    (void)handle;
    return fails() || unlink(on_disk(library_paths[file]));
}

struct library_folder disk_library(void)
{
    return (struct library_folder){NULL, list_library, move, delete};
}

/* ---- The folders ---- */

static uint32_t number_of(const char *path)
{
    uint32_t hash = 0x811c9dc5;
    while (*path) {
        hash = (hash ^ (unsigned char)*path++) * 16777619;
    }
    return hash;
}

static enum fat_result list_folder(void *handle, const struct tree *t, uint32_t at, uint32_t cluster,
                                   const struct fat_visitor *visitor)
{
    (void)handle;
    char path[2048], child[4096];
    assert(tree_path(t, at, path, sizeof path));
    if (fails() || (*path && named("FAIL_DIR", path))) {
        return FAT_IO;
    }
    struct dirent **names;
    int count = scandir(on_disk(path), &names, NULL, alphasort);
    if (count < 0) {
        return FAT_IO;
    }
    enum fat_result result =
        visitor->extent && visitor->extent(visitor->ctx, cluster, 1) ? FAT_STOPPED : FAT_OK;
    for (int i = 0; i < count; i++) {
        const char *name = names[i]->d_name;
        struct stat s;
        snprintf(child, sizeof child, "%s/%s", path, name);
        if (strcmp(name, ".") && strcmp(name, "..") && result == FAT_OK && !stat(on_disk(child), &s) &&
            !(getenv("HIDE") && !strcmp(name, getenv("HIDE")))) {
            struct fat_entry e = {.cluster = number_of(child),
                                  .size = S_ISDIR(s.st_mode) ? 0 : (uint32_t)s.st_size,
                                  .modified = (uint32_t)s.st_mtime,
                                  .folder = S_ISDIR(s.st_mode)};
            assert(strlen(name) < sizeof e.name);
            memcpy(e.name, name, strlen(name) + 1);
            if (visitor->entry(visitor->ctx, &e)) {
                result = FAT_STOPPED;
            }
        }
        free(names[i]);
    }
    free(names);
    return result;
}

/* ---- The songs ---- */

struct rv_file {
    int fd;
    uint32_t position;
};

int rv_file_open_path(rv_extension_handle owner, const char *path, struct rv_file **file)
{
    static struct rv_file one;
    (void)owner;
    assert(strlen(path) <= 255);
    one = (struct rv_file){fails() || named("FAIL_OPEN", path) ? -1 : open(on_disk(path), O_RDONLY), 0};
    *file = &one;
    open_files += one.fd >= 0;
    return one.fd < 0 ? RV_NOT_FOUND : RV_OK;
}

int rv_file_size(rv_extension_handle owner, struct rv_file *file, uint32_t *bytes)
{
    (void)owner;
    struct stat s;
    assert(!fstat(file->fd, &s));
    *bytes = (uint32_t)s.st_size;
    return RV_OK;
}

int rv_file_seek(rv_extension_handle owner, struct rv_file *file, uint32_t at)
{
    (void)owner;
    file->position = at;
    return RV_OK;
}

int rv_file_read(rv_extension_handle owner, struct rv_file *file, void *out, uint32_t n, uint32_t *got)
{
    (void)owner;
    const char *at = getenv("SONG_READ_FAIL");
    int bad = fails() || (at && file->position + n > (uint32_t)atoi(at));
    ssize_t r = bad ? -1 : pread(file->fd, out, n, file->position);
    *got = r < 0 ? 0 : (uint32_t)r;
    file->position += *got;
    return r < 0 ? RV_NOT_FOUND : RV_OK;
}

void rv_file_close(rv_extension_handle owner, struct rv_file *file)
{
    (void)owner;
    close(file->fd);
    open_files--;
}

/* A format extension for FLAC that takes one or two channels. */
int(codec_probe)(const char *path, struct codec_format *out)
{
    (void)out;
    const char *end = strrchr(path, '.');
    static const char *const names[] = {".flac", ".opus", ".ogg", ".wv"};
    for (unsigned i = 0; end && i < 4; i++) {
        if (!strcmp(end, names[i]) && !getenv("NOCODEC")) {
            return 1;
        }
    }
    return 0;
}

enum codec_open_result(codec_inspect)(const char *path, const struct codec_input *input,
                                      struct codec_format *out)
{
    unsigned char b[42];
    if (!codec_probe(path, NULL)) {
        return CODEC_OPEN_APPLE;
    }
    if (input->read(input->context, 0, b, sizeof b) != sizeof b) {
        return CODEC_OPEN_RETRY;
    }
    if (strcmp(strrchr(path, '.'), ".flac")) {
        *out = (struct codec_format){.rate = 48000, .channels = 2, .bits = 16, .frames = 48000};
        return CODEC_OPEN_STARTED;
    }
    out->rate = (uint32_t)b[18] << 12 | b[19] << 4 | b[20] >> 4;
    out->channels = (b[20] >> 1 & 7) + 1;
    out->bits = 16;
    out->frames = 44100;
    return memcmp(b, "fLaC", 4) || out->channels > 2 ? CODEC_OPEN_REFUSED : CODEC_OPEN_STARTED;
}

int(codec_read_tags)(const char *path, const struct codec_input *input, const struct codec_tag_sink *sink)
{
    (void)path, (void)input, (void)sink;
    return 0;
}

/* The firmware's part, with a made-up key. */
int ITunesDB_DeriveHashKey(const uint8_t *id, uint8_t *key)
{
    memset(key, id[0], 20);
    return fails();
}

int Sha1HwStream_Create(void **out)
{
    if (fails()) {
        return -1;
    }
    *out = malloc(0x60);
    Sha1_Init(*out);
    return 0;
}

int Sha1HwStream_Update(void *stream, const void *data, uint32_t bytes)
{
    Sha1_Update(stream, data, bytes);
    return 0;
}

int Sha1HwStream_Finish(void *stream, uint8_t *digest)
{
    Sha1_Final(digest, stream);
    free(stream);
    return 0;
}

int rv_format(char *out, unsigned size, const char *format, ...)
{
    va_list list;
    va_start(list, format);
    int n = vsnprintf(out, size, format, list);
    va_end(list);
    return n;
}

int Zlib_InflateInit(struct z_stream_s *z, const char *version, int bytes)
{
    return fails() ? -4 : inflateInit_((z_streamp)z, version, bytes);
}

int Zlib_Inflate(struct z_stream_s *z, int flush)
{
    return inflate((z_streamp)z, flush);
}

int Zlib_InflateEnd(struct z_stream_s *z)
{
    return inflateEnd((z_streamp)z);
}

/* ---- The import ---- */

static uint32_t reads, step_calls;

static struct tags_work work;

static enum tags_result read_song(void *handle, const char *path, struct tags *out, song_visit visit,
                                  void *context)
{
    (void)handle;
    reads++;
    return song_read(NULL, path, &work, out, visit, context);
}

static int read_picture(void *handle, const char *path, song_visit visit, void *context)
{
    (void)handle;
    return song_picture(NULL, path, &work, visit, context);
}

static int step(void *handle, uint32_t done, uint32_t songs)
{
    (void)handle;
    assert(done <= songs);
    const char *at = getenv("STOP_AT");
    return at && ++step_calls >= (uint32_t)atoi(at);
}

static void saving(void *handle)
{
    (void)handle;
}

static void note(void *handle, enum sync_note kind, const char *path, const char *why)
{
    static const char *const kinds[] = {"ignored", "skipped", "later", "list", "entry", "kept", "changed"};
    fprintf(handle, "%s | %s | %s\n", kinds[kind], path, why);
}

static struct tree old_tree, tree;

static int load_tree(const char *path)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) {
        return 0;
    }
    old_tree.words = malloc(4u << 20);
    old_tree.used = old_tree.capacity = (uint32_t)fread(old_tree.words, 4, 1 << 20, f);
    fclose(f);
    assert(tree_valid(&old_tree));
    return 1;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    root = argv[1];
    fail_at = getenv("FAIL") ? (uint32_t)atoi(getenv("FAIL")) : 0;
    limit = getenv("MB") ? (uint32_t)atoi(getenv("MB")) << 20 : limit;
    const char *saved = getenv("TREE");
    int known = load_tree(saved);
    tree.capacity = 1 << 20;
    tree.words = malloc(4u << 20);
    struct tree_reader reader = {NULL, number_of("/"), list_folder};
    enum tree_result built = tree_build(&tree, &reader, known ? &old_tree : NULL, NULL);
    FILE *notes = fopen(on_disk("notes.txt"), "w");
    struct sync_host host = {notes, get, release, read_song, read_picture, step, saving, note};
    static const unsigned char id[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    struct sync_input in = {&tree, &reader, id, 1700000000, (uint32_t)getpid()};
    struct sync_counts c = {.why = "the disk cannot be read"};
    enum sync_result r = built == TREE_OK ? sync_run(&host, &in, &c) : SYNC_FAILED;
    fclose(notes);
    assert(!memory && !open_files);
    if (r == SYNC_DONE && saved) {
        FILE *f = c.again ? NULL : fopen(saved, "wb");
        if (f) {
            /* With the new library in it. */
            struct tree settled = {.words = malloc(4u << 20), .capacity = 1 << 20};
            fail_at = 0;
            assert(tree_commit(&settled, &reader, &tree) == TREE_OK && tree_valid(&settled));
            fwrite(settled.words, 4, settled.used, f);
            free(settled.words);
            fclose(f);
        }
    }
    printf("tracks=%u added=%u updated=%u moved=%u removed=%u skipped=%u playlists=%u foreign=%u wrote=%u "
           "again=%u covers=%u ended=%u reads=%u peak=%u calls=%u steps=%u%s%s\n",
           c.songs, c.added, c.updated, c.moved, c.removed, c.skipped, c.lists, c.foreign, c.wrote, c.again,
           c.covers, c.ended, reads, peak, calls, step_calls,
           r == SYNC_FAILED    ? " | "
           : r == SYNC_STOPPED ? " | stopped"
                               : "",
           r == SYNC_FAILED ? c.why : "");
    return r;
}
