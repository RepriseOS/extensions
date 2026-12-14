/* SPDX-License-Identifier: GPL-3.0-only */
/* FAT record layout, dates and heapsort adapted from aurelian-th/ipod-things
 * Folder Sync, 2026-12-14. The legacy file API uses volume zero and a data fork. */
#include "port.h"
#include "libsync.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

struct path {
    uint16_t volume;
    char name[258];
};

static int disk_path(struct path *out, const char *path)
{
    while (*path == '/') path++;
    out->volume = 0;
    size_t i = 0;
    for (; path[i]; i++) {
        if (i >= sizeof out->name - 1) return 0;
        out->name[i] = path[i] == '/' ? '\\' : path[i];
    }
    out->name[i] = 0;
    return 1;
}

static void *files[8];

static int open_file(const char *path, int mode)
{
    struct path p;
    if (!disk_path(&p, path)) return -1;
    for (int i = 0; i < 8; i++) {
        if (files[i]) continue;
        void *file = NULL;
        int rc = File_OpenLegacyPath(&p, 0x64617461, mode, &file);
        if (rc == LS_MISSING || rc == -120) return LS_MISSING; /* file or directory missing */
        if (rc || !file) return rc < 0 ? rc : -1;
        files[i] = file;
        return i;
    }
    return -1;
}

int ls_open_r(const char *path) { return open_file(path, 1); }
int ls_open_w(const char *path) { return open_file(path, 2); }

long ls_read(int fd, void *data, long size)
{
    long total = 0;
    while (total < size) {
        uint32_t got = 0;
        int rc = File_ReadLegacyHandle(files[fd], (uint8_t *)data + total, size - total, 0, &got);
        if (rc && rc != -39) return -1;
        if (!got) break;
        total += got;
        if (rc) break;
    }
    return total;
}

long ls_write(int fd, const void *data, long size)
{
    uint32_t written = 0;
    if (File_WriteLegacyHandle(files[fd], data, size, 1, &written)) return -1;
    return written;
}

long ls_seek(int fd, long offset)
{
    if (offset < 0 || File_SeekLegacyHandle64(files[fd], offset, 0)) return -1;
    return offset;
}

long ls_fsize(int fd)
{
    uint32_t bytes;
    if (File_GetLegacyHandleSize(files[fd], &bytes) || bytes > INT32_MAX) return -1;
    return (long)bytes;
}

int ls_close(int fd)
{
    int rc = File_CloseLegacyHandle(files[fd]);
    files[fd] = NULL;
    return rc ? -1 : 0;
}

int ls_remove(const char *path)
{
    struct path p;
    if (!disk_path(&p, path)) return -1;
    return File_DeleteLegacyPath(&p) ? -1 : 0;
}

typedef void (*init_path_fn)(void *, const char *);
static const init_path_fn init_path = (init_path_fn)0x0826fc7c;

int ls_rename(const char *from, const char *to)
{
    struct path p;
    if (!disk_path(&p, from)) return -1;
    const char *leaf = to;
    for (const char *s = to; *s; s++)
        if (*s == '/') leaf = s + 1;

    uint32_t a[2], b[2];
    init_path(a, p.name);
    init_path(b, leaf);
    int rc = File_RenameNativePaths((void *)a, (void *)b, 0);
    NativePath_Destroy((void *)b);
    NativePath_Destroy((void *)a);
    return rc ? -1 : 0;
}

/* Apple's FAT search returns the timestamp and file length with the name.
 * Check the filesystem before using the FAT-only methods. */
typedef void (*lock_fn)(void *, int);
typedef void *(*volume_fn)(void *, int);
typedef void (*release_fn)(void *);
typedef void (*pattern_fn)(void *, void *);
typedef int (*first_fn)(void *, const char *);
typedef int (*next_fn)(void *);

static void *lock_disk(uint32_t *lock)
{
    ((lock_fn)0x081fcf5c)(lock, 0);
    return ((volume_fn)0x0817faa4)(lock, 1);
}

static void unlock_disk(uint32_t *lock)
{
    ((release_fn)0x081fcf88)(lock);
}

/* Match RepriseOS eject.c. Flush the filesystem without draining the volume
 * while Folder Sync still needs to reopen files for verification. */
int sync_flush(void)
{
    uint32_t lock[4];
    void *disk = lock_disk(lock);
    int result = -1;
    if (disk && *(uint32_t *)disk == 0x089947e0) {
        typedef int (*flush_fn)(void *);
        flush_fn flush = (*(flush_fn **)disk)[0x30 / 4];
        result = flush(disk);
    }
    unlock_disk(lock);
    return result;
}

int sync_mount(void)
{
    typedef int (*mount_fn)(int);
    ((mount_fn)0x080e4694)(0);
    uint32_t lock[4];
    void *disk = lock_disk(lock);
    int fat = disk && *(uint32_t *)disk == 0x089947e0;
    unlock_disk(lock);
    return fat;
}

uint32_t fs_dos_mktime(uint16_t date, uint16_t time)
{
    static const uint16_t cum[12] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
    };
    uint32_t y = 1980u + (date >> 9);
    uint32_t m = (date >> 5) & 15u;
    uint32_t d = date & 31u;
    uint32_t days;
    if (m < 1u) m = 1u;
    if (m > 12u) m = 12u;
    days = (y - 1970u) * 365u + (y - 1969u) / 4u - (y - 1901u) / 100u +
           (y - 1601u) / 400u + cum[m - 1u] + (d ? d - 1u : 0u);
    if (m > 2u && ((y % 4u == 0u && y % 100u != 0u) || y % 400u == 0u))
        days++;
    return days * 86400u + (time >> 11) * 3600u + ((time >> 5) & 63u) * 60u +
           (time & 31u) * 2u;
}

struct search {
    uint32_t lock[4];
    uint8_t record[0x300];
    int available;
};

void *ls_opendir(const char *path)
{
    struct path p;
    if (!disk_path(&p, path) || strlen(p.name) + 5 > sizeof p.name) return NULL;
    memcpy(p.name + strlen(p.name), "\\*.*", 5);

    struct search *dir = rv_alloc(sync_self, sizeof *dir);
    if (!dir) return NULL;
    void *disk = lock_disk(dir->lock);
    if (!disk || *(uint32_t *)disk != 0x089947e0) {
        unlock_disk(dir->lock);
        rv_free(sync_self, dir);
        return NULL;
    }
    uint32_t pattern[2];
    init_path(pattern, p.name);
    ((pattern_fn)0x081b3464)(disk, pattern);
    dir->available = ((first_fn)0x082d8cb8)(dir->record, NativeString_GetUtf8((void *)pattern));
    NativePath_Destroy((void *)pattern);
    if (!dir->available) {
        unlock_disk(dir->lock);
        rv_free(sync_self, dir);
        return NULL;
    }
    return dir;
}

int ls_readdir(void *handle, struct ls_dirent *entry)
{
    struct search *dir = handle;
    while (dir->available || ((next_fn)0x082d8de4)(dir->record)) {
        dir->available = 0;
        uint8_t *r = dir->record;
        uint8_t attr = r[0x11c];
        if (attr & 0x0e) continue;
        entry->name = (const char *)r + 0x0d;
        entry->is_dir = !!(attr & 0x10);
        uint16_t date, time;
        memcpy(&time, r + 0x11e, 2);
        memcpy(&date, r + 0x120, 2);
        memcpy(&entry->size, r + 0x124, 4);
        entry->mtime = fs_dos_mktime(date, time);
        return 1;
    }
    return 0;
}

void ls_closedir(void *handle)
{
    struct search *dir = handle;
    ((release_fn)0x082d8704)(dir->record);
    unlock_disk(dir->lock);
    rv_free(sync_self, dir);
}

/* RTC DateTime layout: [0]=sec, [1]=min, [2]=hour, [3]=day, [4]=month, [6..7]=year LE. */
uint32_t sync_time(void)
{
    uint8_t dt[16];
    int y, m, d;
    long days;
    memset(dt, 0, sizeof dt);
    RTC_ReadDateTime((struct DateTime *)dt);
    y = dt[6] | (dt[7] << 8);
    m = dt[4];
    d = dt[3];
    if (y < 1970) y = 2009;
    if (m < 1 || m > 12) m = 1;
    if (d < 1 || d > 31) d = 1;
    if (m <= 2) { y--; m += 12; }
    days = 365L * y + y / 4 - y / 100 + y / 400 + (153L * (m - 3) + 2) / 5 + d - 719469;
    return (uint32_t)(days * 86400L + dt[2] * 3600L + dt[1] * 60L + dt[0]);
}


int ls_art_directory(const char *path)
{
    Directory_CreateWithParents(path, 0);
    void *dir = ls_opendir(path);
    if (!dir) return 0;
    ls_closedir(dir);
    return 1;
}
