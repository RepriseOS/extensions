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

static void *files[12];

static int open_file(const char *path, int mode)
{
    struct path p;
    if (!disk_path(&p, path)) return -1;
    for (unsigned i = 0; i < sizeof files / sizeof *files; i++) {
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

enum {
    FAT_VOLUME = 0x089947e0,
    HFS_VOLUME = 0x0899488c,
    HFS_CATALOG = 0x218,
    HFS_PLUS = 0x482b,
    HFS_END = 48,
    HFS_INDEX_LIMIT = 0x7fff,
};

static uint32_t filesystem(void *disk)
{
    if (!disk) return 0;
    uint32_t table = RV_FIELD(disk, 0, uint32_t);
    if (table == FAT_VOLUME) return table;
    if (table == HFS_VOLUME && RV_FIELD(disk, HFS_CATALOG + 2, uint16_t) == HFS_PLUS)
        return table;
    return 0;
}

#ifndef FOLDERSYNC_HOST_TEST
typedef void (*init_path_fn)(void *, const char *);
static const init_path_fn init_path = (init_path_fn)0x0826fc7c;

typedef void (*lock_fn)(void *, int);
typedef void *(*volume_fn)(void *, int);
typedef void (*release_fn)(void *);
typedef void (*pattern_fn)(void *, void *);
typedef int (*first_fn)(void *, const char *);
typedef int (*next_fn)(void *);
typedef int (*hfs_info_fn)(void *, void *, void *);
typedef void *(*hfs_entry_fn)(void *);
typedef int (*hfs_read_fn)(void *, uint32_t, uint16_t, void *, uint32_t *, uint16_t *);

static const hfs_info_fn hfs_info = (hfs_info_fn)0x081b4a9c;
static const hfs_entry_fn hfs_init = (hfs_entry_fn)0x081b55cc;
static const hfs_entry_fn hfs_destroy = (hfs_entry_fn)0x081b55fc;
static const hfs_read_fn hfs_read = (hfs_read_fn)0x08046b64;
static const pattern_fn fat_pattern = (pattern_fn)0x081b3464;
static const first_fn fat_first = (first_fn)0x082d8cb8;
static const next_fn fat_next = (next_fn)0x082d8de4;
static const release_fn fat_close = (release_fn)0x082d8704;

static void *lock_disk(uint32_t *lock)
{
    ((lock_fn)0x081fcf5c)(lock, 0);
    return ((volume_fn)0x0817faa4)(lock, 1);
}

static void unlock_disk(uint32_t *lock)
{
    ((release_fn)0x081fcf88)(lock);
}

static int flush_disk(void *disk)
{
    typedef int (*flush_fn)(void *);
    return RV_METHOD(disk, 0x30, flush_fn)(disk);
}

static void mount_disk(void)
{
    typedef int (*mount_fn)(int);
    ((mount_fn)0x080e4694)(0);
}
#endif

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

/* Match RepriseOS eject.c. Flush the filesystem without draining the volume
 * while Folder Sync still needs to reopen files for verification. */
int sync_flush(void)
{
    uint32_t lock[4];
    void *disk = lock_disk(lock);
    int result = filesystem(disk) ? flush_disk(disk) : -1;
    unlock_disk(lock);
    return result;
}

static const char *volume_name, *dir_error;
static int dir_code;

const char *sync_filesystem(void) { return volume_name; }

const char *sync_dir_error(int *code)
{
    *code = dir_code;
    return dir_error;
}

int sync_mount(void)
{
    mount_disk();
    uint32_t lock[4];
    void *disk = lock_disk(lock);
    int supported = filesystem(disk);
    volume_name = supported == HFS_VOLUME ? "HFS+" : "FAT32";
    unlock_disk(lock);
    return supported != 0;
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

struct fat_search {
    uint8_t record[0x300];
    int available;
};

struct hfs_search {
    void *catalog;
    uint32_t folder;
    uint16_t count, index;
    _Alignas(8) uint8_t record[0x238];
};

struct search {
    uint32_t lock[4];
    uint32_t volume;
    union {
        struct fat_search fat;
        struct hfs_search hfs;
    };
};

static int open_fat(struct fat_search *dir, void *disk, struct path *path)
{
    size_t length = strlen(path->name);
    dir_error = "FAT search pattern too long";
    if (length + 5 > sizeof path->name) return 0;
    dir_error = "FAT search returned no entry";
    memcpy(path->name + length, "\\*.*", 5);

    uint32_t pattern[2];
    init_path(pattern, path->name);
    fat_pattern(disk, pattern);
    dir->available = fat_first(dir->record, NativeString_GetUtf8((void *)pattern));
    NativePath_Destroy((void *)pattern);
    return dir->available;
}

static int open_hfs(struct hfs_search *dir, void *disk, const char *path)
{
    /* The 108-byte catalog info takes an optional output pointer at +18. */
    _Alignas(4) uint8_t info[108] = {0};
    uint32_t name[2];
    init_path(name, path);
    int rc = hfs_info(disk, name, info);
    NativePath_Destroy((void *)name);
    dir_error = rc ? "HFS catalog lookup" : "invalid folder or entry count";
    dir_code = rc;
    if (rc || !(info[30] & 0x10)) return 0;

    dir->catalog = (uint8_t *)disk + HFS_CATALOG;
    dir->folder = RV_FIELD(info, 48, uint32_t);
    dir->count = RV_FIELD(info, 52, uint16_t);
    dir->index = 0;
    return dir->folder && dir->count < HFS_INDEX_LIMIT;
}

void *ls_opendir(const char *path)
{
    struct path p;
    dir_code = 0;
    dir_error = "path too long";
    if (!disk_path(&p, path)) return NULL;
    dir_error = "directory allocation failed";

    struct search *dir = rv_alloc(sync_self, sizeof *dir);
    if (!dir) return NULL;
    void *disk = lock_disk(dir->lock);
    dir_error = "unsupported volume";
    dir->volume = filesystem(disk);
    if (dir->volume == FAT_VOLUME && open_fat(&dir->fat, disk, &p)) return dir;
    if (dir->volume == HFS_VOLUME && open_hfs(&dir->hfs, disk, p.name)) return dir;

    unlock_disk(dir->lock);
    rv_free(sync_self, dir);
    return NULL;
}

/* OSOS starts the second sector 13 bytes per slot into the name. The first
 * sector holds 13 UTF-16 units per slot and terminates its UTF-8 output.
 * Advance over any extra bytes, keeping the converter's four-byte reserve. */
uint32_t sync_fat_lfn_continue(char *dst, uint32_t capacity, uint32_t entries,
                               uint32_t slots, const void *next)
{
    if (capacity > 256 || slots > 16) return (uintptr_t)dst;
    while (capacity && *dst) {
        dst++;
        capacity--;
    }
    if (capacity <= 4) return (uintptr_t)dst;
    return rv_hook_next(next, (uintptr_t)dst, capacity, entries, slots, 0, 0);
}

static int read_fat(struct fat_search *dir, struct ls_dirent *entry)
{
    while (dir->available || fat_next(dir->record)) {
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

static int usable_name(const char *name)
{
    if (name[0] == '.') return 0;
    /* OSOS paths and iTunesDB locations use different separators. */
    for (; *name; name++)
        if (*name == ':' || *name == '/' || *name == '\\') return 0;
    return 1;
}

/* FAT can enumerate a leading space that the legacy open call can't resolve.
 * Use the same entry's 8.3 name, never a trimmed or guessed filename. */
int sync_playlist_alias(char *path, uint32_t capacity, uint32_t size)
{
    char *leaf = path + strlen(path);
    while (leaf > path && leaf[-1] != '/') leaf--;
    if (leaf == path || *leaf != ' ' || strcmp(sync_filesystem(), "FAT32")) return 0;
    leaf[-1] = 0;
    struct search *dir = ls_opendir(path);
    leaf[-1] = '/';
    if (!dir) return 0;

    struct ls_dirent e;
    int found = 0;
    while (dir->volume == FAT_VOLUME && read_fat(&dir->fat, &e)) {
        if (e.is_dir || e.size != size || strcmp(e.name, leaf)) continue;
        const char *base = (const char *)dir->fat.record, *ext = base + 9;
        if (base[8] || ext[3] || !*base || !*ext || !usable_name(base) || !usable_name(ext))
            break;
        size_t n = strlen(base), m = strlen(ext);
        /* FAT pads the short name and extension to eight and three bytes. */
        while (n && base[n - 1] == ' ') n--;
        while (m && ext[m - 1] == ' ') m--;
        if (!n || !m || (size_t)(leaf - path) + n + m + 2 > capacity) break;
        memcpy(leaf, base, n);
        leaf[n] = '.';
        memcpy(leaf + n + 1, ext, m + 1);
        found = 1;
        break;
    }
    ls_closedir(dir);
    return found;
}

/* Apple's HFS directory iterator drops the modification date and treats every
 * catalog error as EOF. Read the same one-based records and check the count. */
static int read_hfs(struct hfs_search *dir, struct ls_dirent *entry)
{
    uint8_t *r = dir->record;
    for (;;) {
        /* Long UTF-8 names belong to the record until the next read or close. */
        if (dir->index) hfs_destroy(r);
        hfs_init(r);
        uint32_t id;
        uint16_t kind;
        dir->index++;
        int rc = hfs_read(dir->catalog, dir->folder, dir->index, r, &id, &kind);
        dir_code = rc;
        dir_error = "HFS catalog read or inconsistent record";
        if (dir->index > dir->count) return rc == HFS_END ? 0 : -1;
        if (rc || RV_FIELD(r, 0x20c, uint32_t) != dir->folder) return -1;

        uint16_t type = RV_FIELD(r, 0, uint16_t);
        if (type != 1 && type != 2) return -1;
        if (RV_FIELD(r, 56, uint16_t) & 0x4000) continue; /* Finder invisible */

        const char *name = RV_FIELD(r, 0x210, const char *);
        if (!name || !*name) return -1;
        if (!usable_name(name)) continue;

        /* OSOS file handles expose only the low word of the data fork length. */
        if (type == 2 && RV_FIELD(r, 92, uint32_t)) continue;

        entry->name = name;
        entry->is_dir = type == 1;
        entry->size = entry->is_dir ? 0 : RV_FIELD(r, 88, uint32_t);
        entry->mtime = RV_FIELD(r, 16, uint32_t) - LS_MAC_EPOCH;
        return 1;
    }
}

int ls_readdir(void *handle, struct ls_dirent *entry)
{
    struct search *dir = handle;
    if (dir->volume == HFS_VOLUME) return read_hfs(&dir->hfs, entry);
    return read_fat(&dir->fat, entry);
}

void ls_closedir(void *handle)
{
    struct search *dir = handle;
    if (dir->volume == HFS_VOLUME) {
        if (dir->hfs.index) hfs_destroy(dir->hfs.record);
    } else {
        fat_close(dir->fat.record);
    }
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


int ls_ensure_directory(const char *path)
{
    Directory_CreateWithParents(path, 0);
    void *dir = ls_opendir(path);
    if (!dir) return 0;
    ls_closedir(dir);
    return 1;
}

/* The sync log goes to the core's log of the extension, a long line as
 * continuation lines that start with "+ ". With no directory lock held, a line
 * may write the waiting lines to disk. */
void ls_diagnostic(const char *format, ...)
{
    enum { PART = 480 };
    static char line[1536];
    va_list args;
    va_start(args, format);
    uint32_t n = rv_vformat(line, sizeof line, format, args);
    va_end(args);
    uint32_t waiting = 0;
    for (uint32_t at = 0; at < n || !n;) {
        uint32_t end = n - at > PART ? at + PART : n;
        while (end < n && end > at + 1 && ((uint8_t)line[end] & 0xc0) == 0x80) end--;
        waiting = rv_log_info(sync_self, "%s%.*s", at ? "+ " : "", (int)(end - at), line + at);
        if (!n) break;
        at = end;
    }
    if (waiting > 2048) rv_log_flush(sync_self);
}

void ls_log_start(void) { rv_log_start(sync_self); }

int ls_log_flush(void) { return rv_log_flush(sync_self) == RV_OK; }
