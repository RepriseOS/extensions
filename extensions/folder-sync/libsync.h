/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */
#ifndef LIBSYNC_H
#define LIBSYNC_H
#include <stdint.h>
#include <stddef.h>

#define LS_MAC_EPOCH 2082844800u

struct ls_dirent {
    const char *name;
    int is_dir;
    uint32_t size;
    uint32_t mtime;      /* seconds since 1970 as the file system reports it */
};

int ls_path(char *out, size_t capacity, const char *base, const char *suffix);

struct ls_opts {
    const char *root;    /* prefix for every path, "" on the iPod */
    uint8_t fwid[8];     /* FireWire GUID, signs the database (hash58) */
    uint32_t now;        /* seconds since 1970 */
    uint8_t seed[8];     /* makes the new dbids unique */
    const char *filesystem;
    uint32_t free_bytes;
    /* Positive for supported, zero for rejected, negative for no decoder. */
    int (*probe)(const char *path, uint32_t *rate, uint64_t *frames);
    void (*progress)(int parsed, int total);
    void (*art_progress)(int processed, int total);
    int (*stop)(void);   /* nonzero once a computer waits for the disk */
};

/* What the screen says about a failed sync. msg has the exact reason, for the log. */
enum ls_error { LS_FAILED, LS_NO_MEMORY, LS_NO_MUSIC, LS_OTHER_IPOD, LS_STOPPED };

struct ls_result {
    uint32_t db_bytes;
    int tracks;          /* tracks in the database afterwards */
    int audio;           /* audio files found under /Music */
    int videos;          /* .m4v and .mp4 files found under /TV Shows */
    int kept, updated, added, removed, skipped;
    int renamed;         /* entries carried over to a moved or renamed file */
    int migrated;        /* entries of an older sync rebuilt (marker or string order) */
    int noalbum;         /* imported tracks without an ALBUM tag (the OS lists those under no album) */
    int verified;        /* 1 after verifying the staged image */
    int reordered;       /* 1 if the track list was put back in id order */
    int wrote;           /* 1 if a new database was written */
    int playcounts;      /* 1 if Play Counts were merged in */
    int playlists, folder_playlists, unmatched, unmatched_desktop;
    int deferred_playlists; /* unreadable M3Us to retry on the next sync */
    enum ls_error error;
    const char *art_error;
    int logged;          /* 1 when the sync log is on disk */
    char msg[96];        /* error, or empty */
};

/* mem: scratch memory, track and sort indexes, imported rows, file list and I/O buffers */
int ls_sync(const struct ls_opts *o, void *mem, size_t memsz, struct ls_result *r);

/* hash58 of a database image, also used to check the FireWire GUID */
void ls_hash58(const uint8_t fwid[8], const uint8_t *db, uint32_t len, uint8_t out[20]);

/* Checks an image against the rules the OS relies on. fwid NULL skips the signature; marker 1
   requires the entry marker on imported tracks (legacy_ok entries may lack it); npl is the expected
   number of our m3u playlists per section, or -1. mem: 64 KB plus 48 bytes per track and album.
   Returns 0, or -1 with msg "verify: ...". */
int ls_verify(const uint8_t *db, uint32_t len, const uint8_t fwid[8], int marker, int legacy_ok, int npl,
              void *mem, size_t memsz, char *msg, size_t msgsz);

/* Port layer: implemented by host.c and by the plugin. */
enum { LS_MISSING = -43 };
int  ls_open_r(const char *path); /* LS_MISSING may hide a disk error, see ls_absent */
int  ls_absent(const char *path); /* 1 once a complete folder listing lacks the file */
int  ls_open_w(const char *path);   /* create or overwrite, remove old file first to truncate */
long ls_read(int fd, void *buf, long n);
long ls_write(int fd, const void *buf, long n);
long ls_seek(int fd, long off);     /* from the start */
long ls_fsize(int fd);
int  ls_close(int fd);
int  ls_remove(const char *path);
int  ls_rename(const char *from, const char *to);
int  ls_ensure_directory(const char *path);
int  ls_open_known(const char *path); /* libsync.c: LS_MISSING only when it is certain */
void *ls_opendir(const char *path);
int  ls_readdir(void *dir, struct ls_dirent *e);   /* 1 entry, 0 end, -1 error */
void ls_closedir(void *dir);
void ls_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
/* The sync log: a line, a new file at the next line, and the lines written to disk (1 when
   they are there). */
void ls_diagnostic(const char *format, ...);
void ls_log_start(void);
int  ls_log_flush(void);
enum ls_progress {
    LS_SCANNING_MUSIC, LS_SCANNING_SHOWS, LS_CHECKING_MOVES, LS_PREPARING_ARTWORK,
    LS_SAVING_ARTWORK, LS_WRITING_LIBRARY,
};
void ls_status(enum ls_progress now);   /* progress line for the screen */

#endif
