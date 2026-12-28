/* SPDX-License-Identifier: GPL-3.0-only */

#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include "../../shared/utf8.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../libsync.h"
#include "flac.h"
#include "wav.h"

static int source_db = -1, staged_rows = -1;
static int staged_db = -1, db_reads, song = -1;
static int staged_art = -1, current_art = -1, art_reads, shard_reads;

int ls_open_r(const char *p)
{
    int fd;

    if (getenv("MISSING_OPEN") && strstr(p, getenv("MISSING_OPEN"))) {
        return LS_MISSING;
    }
    if (getenv("FAIL_OPEN") && strstr(p, getenv("FAIL_OPEN"))) {
        return -1;
    }
    if (getenv("FAT_NAMES") && strstr(p, "/M\x99$Q.wav")) {
        char name[1024];
        snprintf(name, sizeof(name), "%.*sShort.wav", (int)(strrchr(p, '/') + 1 - p), p);
        return open(name, O_RDONLY);
    }
    if (getenv("CESU_NAMES") && strstr(p, "\xed\xa0\xbc\xed\xbd\x94.wav")) {
        char name[1024];
        snprintf(name, sizeof(name), "%.*sBurger.wav", (int)(strrchr(p, '/') + 1 - p), p);
        return open(name, O_RDONLY);
    }

    fd = open(p, O_RDONLY);
    if (fd >= 0 && (fd == song || strstr(p, ".opus"))) {
        song = strstr(p, ".opus") ? fd : -1;
    }
    if (fd >= 0 && strstr(p, "/iTunesDB") && !strstr(p, "/iTunesDB.")) {
        source_db = fd;
    }
    if (fd >= 0 && strstr(p, "/iTunesDB.rfs-rows")) {
        staged_rows = fd;
    }
    if (fd >= 0 && strstr(p, "/iTunesDB.rfs-new")) {
        staged_db = fd;
        ++db_reads;
    }
    if (fd >= 0 && strstr(p, "/ArtworkDB") && !strstr(p, "/ArtworkDB.")) {
        current_art = fd;
    }
    if (fd >= 0 && strstr(p, "/ArtworkDB.rfs-new")) {
        staged_art = fd;
        ++art_reads;
        ++shard_reads;
    }

    return fd < 0 && errno == ENOENT ? LS_MISSING : fd;
}

int ls_absent(const char *p)
{
    struct stat s;
    return stat(p, &s) && errno == ENOENT;
}

int ls_open_w(const char *p)
{
    if (strstr(p, "/ArtworkDB.rfs-new")) {
        shard_reads = 0;
    }
    return open(p, O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
}

long ls_read(int fd, void *b, long n)
{
    long got;

    if (fd == source_db) {
        assert(n <= 16384);
        assert(lseek(fd, 0, SEEK_CUR) % 4096 == 0 && (uintptr_t)b % 32 == 0);
        if (getenv("DB_READ_FAIL") && lseek(fd, 0, SEEK_CUR) > 32768) {
            return -1;
        }
    }
    if (fd == song && getenv("SONG_READ_FAIL") &&
        lseek(fd, 0, SEEK_CUR) >= atoi(getenv("SONG_READ_FAIL"))) {
        return -1;
    }
    if (fd == staged_art || fd == current_art) {
        assert((uintptr_t)b % 32 == 0);
    }
    if (fd == staged_art) {
        long remaining = ls_fsize(fd) - lseek(fd, 0, SEEK_CUR);
        long chunk = shard_reads == 1 ? 16384 : 256;
        assert(n == (remaining < chunk ? remaining : chunk));
    }
    if (fd == staged_db && n > 16) {
        assert((uintptr_t)b % 32 == 0);
        assert(n <= (db_reads == 1 ? 16384 : 256));
    }

    got = read(fd, b, n);
    static int injected;

    if (got > 0 && fd == staged_rows && !injected && getenv("ROW_BAD_READ")) {
        ((uint8_t *)b)[0] ^= 1;
        injected = 1;
    }
    if (got > 0 && (fd == staged_db || fd == staged_art)) {
        const char *bad_reads = getenv(fd == staged_db ? "DB_BAD_READS" : "ART_BAD_READS");
        int attempt = fd == staged_db ? db_reads : art_reads;

        if (bad_reads && attempt <= atoi(bad_reads) && lseek(fd, 0, SEEK_CUR) == ls_fsize(fd)) {
            ((uint8_t *)b)[got - 1] ^= 1;
        }
    }
    return got;
}

long ls_write(int fd, const void *b, long n)
{
    if (getenv("SHORT_WRITE") && n > 4096) {
        n = 4096;
    }
    if (getenv("FAIL_WRITE")) {
        return -1;
    }
    if (getenv("CORRUPT") && n > 500) {
        uint8_t *copy = malloc(n);
        long written;

        memcpy(copy, b, n);
        copy[500] ^= 0x40;
        written = write(fd, copy, n);
        free(copy);
        return written;
    }

    return write(fd, b, n);
}

long ls_seek(int fd, long off)
{
    return lseek(fd, off, SEEK_SET);
}

int ls_close(int fd)
{
    if (fd == source_db) {
        source_db = -1;
    }
    if (fd == staged_db) {
        staged_db = -1;
    }
    if (fd == staged_art) {
        staged_art = -1;
    }
    if (fd == staged_rows) {
        staged_rows = -1;
    }
    if (fd == current_art) {
        current_art = -1;
    }

    return close(fd);
}

int ls_remove(const char *p)
{
    return unlink(p);
}

int ls_rename(const char *from, const char *to)
{
    static int art_attempts;

    if (strstr(from, "/ArtworkDB.rfs-new")) {
        ++art_attempts;
        if (getenv("ART_SECOND_FAIL") && art_attempts > 1) {
            return -1;
        }
        if (getenv("ART_SWAP_FAIL") || (getenv("ART_BUSY") && art_attempts == 1)) {
            return -1;
        }
    }
    if (getenv("FAIL_SWAP") && strstr(from, ".rfs-new")) {
        return -1;
    }
    if (getenv("FAIL_RESTORE") && strstr(from, ".rfs-old")) {
        return -1;
    }

    return rename(from, to);
}

long ls_fsize(int fd)
{
    struct stat s;
    return fstat(fd, &s) ? -1 : s.st_size;
}

void *ls_opendir(const char *p)
{
    if (getenv("FAIL_DIR") && strstr(p, getenv("FAIL_DIR"))) {
        return NULL;
    }
    return opendir(p);
}

/* Read a directory entry valid until the next call. */
int ls_readdir(void *d, struct ls_dirent *e)
{
    struct dirent *next;
    const char *unreadable;
    struct stat s;

    errno = 0;
    next = readdir(d);
    if (!next) {
        return errno ? -1 : 0;
    }

    unreadable = getenv("FAIL_ENTRY");
    if (unreadable && !strcmp(next->d_name, unreadable)) {
        return -1;
    }

    static unsigned seen;

    if (getenv("PARTIAL") && next->d_name[0] != '.' && ++seen > 1) {
        return 0;
    }

    if (fstatat(dirfd(d), next->d_name, &s, 0)) {
        return -1;
    }
    if (getenv("SHORT_READ") && !strcmp(next->d_name, getenv("SHORT_READ"))) {
        ++s.st_size;
    }

    *e = (struct ls_dirent){next->d_name, S_ISDIR(s.st_mode), s.st_size, s.st_mtime};
    if (getenv("FAT_NAMES") && !strcmp(e->name, "Short.wav")) {
        e->name = "M\x99$Q.wav";
    }
    if (getenv("CESU_NAMES")) {
        if (!strcmp(e->name, "Burger.wav") && getenv("HIDE_BURGER")) {
            return 0;
        }
        if (!strcmp(e->name, "Burger.wav")) {
            e->name = "\xed\xa0\xbc\xed\xbd\x94.wav";
        }
        if (!strcmp(e->name, "Fancy.gif")) {
            e->name = "\xed\xa0\xb5\xed\xb7\x99.gif";
        }
    }

    return 1;
}

void ls_closedir(void *d)
{
    closedir(d);
}

void ls_status(enum ls_progress now)
{
    (void)now;
}

/* The core's log as the host sees it: Reprise/Logs/folder-sync/<n>.log, a new file after
 * ls_log_start, a run's first line continuing the newest file, the newest 5 kept. */
static const char *log_root;
static FILE *log_file;
static int log_fresh, log_failed;

static int log_folder(char *path, size_t size)
{
    snprintf(path, size, "%s/Reprise", log_root);
    mkdir(path, 0700);
    snprintf(path, size, "%s/Reprise/Logs", log_root);
    mkdir(path, 0700);
    snprintf(path, size, "%s/Reprise/Logs/folder-sync", log_root);
    mkdir(path, 0700);
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

static void log_open(int fresh)
{
    char folder[1024], path[1100];
    if (log_file) {
        fclose(log_file);
    }
    log_file = NULL;
    if (getenv("FAIL_LOG") || !log_folder(folder, sizeof folder)) {
        log_failed = 1;
        return;
    }
    int newest = 0;
    DIR *d = opendir(folder);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (atoi(e->d_name) > newest) {
            newest = atoi(e->d_name);
        }
    }
    if (d) {
        closedir(d);
    }
    if (!fresh && newest) {
        snprintf(path, sizeof path, "%s/%d.log", folder, newest);
        log_file = fopen(path, "a");
    } else {
        for (int n = newest - 4; n > 0 && n > newest - 40; n--) {
            snprintf(path, sizeof path, "%s/%d.log", folder, n);
            unlink(path);
        }
        snprintf(path, sizeof path, "%s/%d.log", folder, newest + 1);
        log_file = fopen(path, "w");
    }
    if (!log_file) {
        log_failed = 1;
    } else {
        fputs("host folder-sync\n", log_file);
    }
}

void ls_diagnostic(const char *format, ...)
{
    if (log_failed) {
        return;
    }
    if (!log_file || log_fresh) {
        log_open(log_fresh);
        log_fresh = 0;
        if (!log_file) {
            return;
        }
    }
    char line[1536], clean[4700];
    va_list ap;
    va_start(ap, format);
    vsnprintf(line, sizeof line, format, ap);
    va_end(ap);
    size_t n = utf8_clean(clean, sizeof clean, line, strlen(line));
    fprintf(log_file, "I %.*s\n", (int)n, clean);
}

void ls_log_start(void)
{
    log_fresh = 1;
    log_failed = 0;
}

int ls_log_flush(void)
{
    return log_file && !log_failed && !fflush(log_file);
}

static int parsed, total;
static int covers, cover_total;

static int stop(void)
{
    static int asked;
    const char *at = getenv("STOP_AT");
    return at && ++asked >= atoi(at);
}

static void art_progress(int count, int maximum)
{
    assert(parsed == total && maximum > 0 && count <= maximum);
    if (!count) {
        assert(!cover_total);
        cover_total = maximum;
    } else {
        assert(maximum == cover_total && count == covers + 1);
    }

    covers = count;
}

static void progress(int count, int maximum)
{
    assert(count >= parsed && count <= maximum);
    parsed = count;
    total = maximum;
}

static uint32_t read_header(void *context, uint64_t offset, void *data, uint32_t bytes)
{
    int fd = *(int *)context;
    ssize_t got = pread(fd, data, bytes, offset);
    return got > 0 ? (uint32_t)got : 0;
}

static int probes;

static int probe(const char *path, uint32_t *rate, uint64_t *frames)
{
    int fd;
    int accepted;

    ++probes;
    if (strstr(path, ".ogg") || strstr(path, ".opus") || strstr(path, ".wv")) {
        *rate = *frames = 48000;
        return 1;
    }
    fd = ls_open_r(path);
    if (fd < 0) {
        return 0;
    }

    accepted = 0;
    if (strstr(path, ".flac")) {
        struct flac flac;
        struct flac_io io = {read_header, &fd, ls_fsize(fd)};

        if (!flac_open(&flac, &io)) {
            *rate = flac.info.rate;
            *frames = flac.info.samples;
            accepted = *rate >= CODEC_RATE_MIN && *rate <= 96000;
        }
    } else {
        struct wav wav = {.read = read_header, .context = &fd, .size = ls_fsize(fd)};

        if (!wav_parse(&wav)) {
            *rate = wav.rate;
            *frames = wav.frames;
            accepted = *rate >= CODEC_RATE_MIN && *rate <= 96000;
        }
    }

    ls_close(fd);
    return accepted;
}

int main(int argc, char **argv)
{
    size_t size;
    void *arena;
    pid_t pid;
    struct ls_result r = {0};
    int rc;

    assert(argc == 2);
    size = (getenv("MB") ? atoi(getenv("MB")) : 48) * 1024u * 1024u;
    arena = malloc(size ? size : 1);
    assert(arena);
    struct ls_opts options = {.root = argv[1],
                              .now = 1700000000,
                              .progress = progress,
                              .filesystem = getenv("FAT_NAMES") ? "FAT32" : NULL,
                              .art_progress = art_progress,
                              .stop = stop,
                              .probe = getenv("NOCODEC") ? NULL : probe,
                              .fwid = {1, 2, 3, 4, 5, 6, 7, 8}};
    pid = getpid();
    memcpy(options.seed, &pid, sizeof(pid));

    if (getenv("SIGN")) {
        char path[1024];
        int fd;
        long bytes;
        uint8_t hash[20];

        snprintf(path, sizeof(path), "%s/iPod_Control/iTunes/iTunesDB", argv[1]);
        fd = open(path, O_RDWR);
        assert(fd >= 0);
        bytes = ls_fsize(fd);
        assert(bytes > 256 && (size_t)bytes < size && read(fd, arena, bytes) == bytes);

        ls_hash58(options.fwid, arena, bytes, hash);
        assert(pwrite(fd, hash, 20, 0x58) == 20);
        close(fd);
    }

    log_root = argv[1];
    rc = 0;
    int runs = getenv("RUNS") ? atoi(getenv("RUNS")) : 1;
    for (int i = 0; i < runs && !getenv("VERIFY_ONLY"); ++i) {
        rc = ls_sync(&options, arena, size, &r);
    }
    if (!rc && (getenv("CHECK_IMAGE") != NULL || getenv("VERIFY_ONLY") != NULL)) {
        char path[1024];
        int fd;
        long bytes;
        uint8_t *image;
        const uint8_t *fwid;

        snprintf(path, sizeof(path), "%s/iPod_Control/iTunes/iTunesDB", argv[1]);
        fd = open(path, O_RDONLY);
        assert(fd >= 0);
        bytes = ls_fsize(fd);
        image = malloc(bytes);
        assert(image && read(fd, image, bytes) == bytes);
        close(fd);
        fwid = getenv("SIGNED_IMAGE") ? options.fwid : NULL;
        rc = ls_verify(image, bytes, fwid, 1, 0, 0, arena, size, r.msg, sizeof(r.msg));
        free(image);
    }
    if (r.art_error) {
        printf("%s ", r.art_error);
    }

    printf("db_reads=%d art_reads=%d ", db_reads, art_reads);
    printf("artwork=%d/%d ", covers, cover_total);
    printf("tracks=%d added=%d kept=%d updated=%d moved=%d removed=%d skipped=%d wrote=%d "
           "verified=%d playlists=%d progress=%d/%d probes=%d %s\n",
           r.tracks, r.added, r.kept, r.updated, r.renamed, r.removed, r.skipped, r.wrote, r.verified,
           r.playlists, parsed, total, probes, r.msg);
    free(arena);
    return rc != 0;
}

int ls_ensure_directory(const char *path)
{
    struct stat s;

    if (!mkdir(path, 0700)) {
        return 1;
    }

    return errno == EEXIST && !stat(path, &s) && S_ISDIR(s.st_mode);
}
