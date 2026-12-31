/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef LIBSYNC_H
#define LIBSYNC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LS_MAC_EPOCH 2082844800u

/* Directory entry borrowed until the next read. */
struct ls_dirent {
    const char *name;
    int is_dir;
    uint32_t size;
    uint32_t mtime;
};

int ls_path(char *out, size_t capacity, const char *base, const char *suffix);

struct ls_opts {
    const char *root;
    uint8_t fwid[8];
    uint32_t now;           /* Unix time */
    uint8_t seed[8];        /* Per-import ID seed */
    const char *filesystem; /* Volume type */
    uint32_t free_bytes;

    /* Positive for supported, zero for rejected, negative for no decoder. */
    int (*probe)(const char *path, uint32_t *rate, uint64_t *frames);
    void (*progress)(int parsed, int total);
    void (*art_progress)(int processed, int total);
    int (*stop)(void);
};

enum ls_error { LS_FAILED, LS_NO_MEMORY, LS_NO_MUSIC, LS_OTHER_IPOD, LS_STOPPED };

struct ls_result {
    uint32_t db_bytes;
    int tracks;
    int audio;
    int videos;

    int kept;
    int updated;
    int added;
    int removed;
    int skipped;
    int renamed;
    int migrated;
    int noalbum;

    int verified;
    int reordered;
    int wrote;
    int playcounts;

    int playlists;
    int folder_playlists;
    int unmatched;
    int unmatched_desktop; /* Unmarked rows absent from the scan */
    int deferred_playlists;

    enum ls_error error;
    int logged;
    const char *art_error;
    char msg[96];
};

int ls_sync(const struct ls_opts *o, void *mem, size_t memsz, struct ls_result *r);

void ls_hash58(const uint8_t fwid[8], const uint8_t *db, uint32_t len, uint8_t out[20]);

/* A NULL fwid skips signature verification. */
int ls_verify(const uint8_t *db, uint32_t len, const uint8_t fwid[8], int marker, int legacy_ok, int npl,
              void *mem, size_t memsz, char *msg, size_t msgsz);

/* Port layer: implemented by host.c and by the plugin. */
enum {
    LS_MISSING = -43,
    LS_OPEN_LIMIT = -10052,
};

int ls_open_r(const char *path);
int ls_absent(const char *path);
int ls_open_known(const char *path); /* Confirm LS_MISSING against a complete listing. */
int ls_open_w(const char *path);     /* create or overwrite, remove old file first to truncate */
long ls_read(int fd, void *buf, long n);
long ls_write(int fd, const void *buf, long n);
long ls_seek(int fd, long off); /* from the start */
long ls_fsize(int fd);
int ls_close(int fd);
int ls_remove(const char *path);
int ls_rename(const char *from, const char *to);
int ls_ensure_directory(const char *path);
void *ls_opendir(const char *path);
int ls_readdir(void *dir, struct ls_dirent *e); /* 1 entry, 0 end, -1 error */
void ls_closedir(void *dir);
void ls_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
void ls_diagnostic(const char *format, ...);
void ls_log_start(void);
int ls_log_flush(void);

enum ls_progress {
    LS_SCANNING_MUSIC,
    LS_SCANNING_SHOWS,
    LS_CHECKING_MOVES,
    LS_PREPARING_ARTWORK,
    LS_SAVING_ARTWORK,
    LS_WRITING_LIBRARY,
};

void ls_status(enum ls_progress now);

#ifdef __cplusplus
}
#endif

#endif /* LIBSYNC_H */
