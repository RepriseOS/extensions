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
        int rc = File_OpenLegacyPath(&p, FileFork_Data, mode, &file);
        if (rc == LS_MISSING) return LS_MISSING;
        if (rc || !file) return rc < 0 ? rc : -1;
        files[i] = file;
        return i;
    }
    return LS_OPEN_LIMIT;
}

int ls_open_r(const char *path) { return open_file(path, FileOpenMode_Read); }
int ls_open_w(const char *path) { return open_file(path, FileOpenMode_Write); }

long ls_read(int fd, void *data, long size)
{
    long total = 0;
    while (total < size) {
        uint32_t got = 0;
        int rc = File_ReadLegacyHandle(files[fd], (uint8_t *)data + total, size - total, 0, &got);
        if (rc && rc != (int)FileError_EndOfFile) return -1;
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

_Static_assert(LS_MISSING == (int)FileError_NotFound, "not found");

enum {
    FAT_VOLUME = ADDR_FatVolume_vtable,
    HFS_VOLUME = ADDR_HfsVolume_vtable,
    HFS_END = 48,
    HFS_INDEX_LIMIT = 0x7fff,
};

static uint32_t filesystem(void *disk)
{
    if (!disk) return 0;
    uint32_t table = RV_FIELD(disk, 0, uint32_t);
    if (table == FAT_VOLUME) return table;
    if (table == HFS_VOLUME &&
        RV_FIELD(disk, HfsVolume_catalog + HfsCatalog_signature, uint16_t) == Hfs_PlusSignature)
        return table;
    return 0;
}

#ifndef FOLDERSYNC_HOST_TEST
static void *lock_disk(uint32_t *lock)
{
    VolumeAccess_Init(lock, 0);
    return FileVolumeRef_GetFileSystem(lock, 1);
}

static void unlock_disk(uint32_t *lock)
{
    VolumeAccess_Destroy(lock);
}

static int flush_disk(void *disk)
{
    typedef int (*flush_fn)(void *);
    return RV_METHOD(disk, FatVolume_flush_method, flush_fn)(disk);
}

static void mount_disk(void)
{
    FileVolume_MountFileSystem(0);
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
    NativePath_InitUtf8((void *)a, p.name);
    NativePath_InitUtf8((void *)b, leaf);
    int rc = File_RenameNativePaths((void *)a, (void *)b, 0);
    NativePath_Destroy((void *)b);
    NativePath_Destroy((void *)a);
    return rc ? -1 : 0;
}

/* Match RepriseOS eject.c. Flush the filesystem without draining the volume
 * while Folder Sync still needs to reopen files for verification. */
int sync_flush(void)
{
    uint32_t lock[VolumeAccess_bytes / sizeof(uint32_t)];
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
    uint32_t lock[VolumeAccess_bytes / sizeof(uint32_t)];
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
    uint8_t record[FatSearch_bytes];
    int available;
};

struct hfs_search {
    void *catalog;
    uint32_t folder;
    uint16_t count, index;
    _Alignas(8) uint8_t record[CatalogRecord_bytes];
};

struct search {
    int hidden; /* list hidden entries too */
    uint32_t lock[VolumeAccess_bytes / sizeof(uint32_t)];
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

    uint32_t pattern[NativePath_bytes / 4];
    NativePath_InitUtf8((void *)pattern, path->name);
    FatVolume_ToDrivePath(disk, (void *)pattern);
    dir->available = Fat_FindFirst(dir->record, NativeString_GetUtf8((void *)pattern));
    NativePath_Destroy((void *)pattern);
    return dir->available;
}

static int open_hfs(struct hfs_search *dir, void *disk, const char *path)
{
    /* Leave the optional name pointer at HfsCatalogInfo_name null. */
    _Alignas(4) uint8_t info[HfsCatalogInfo_bytes] = {0};
    uint32_t name[NativePath_bytes / 4];
    NativePath_InitUtf8((void *)name, path);
    int rc = HfsVolume_GetInfo(disk, (void *)name, info);
    NativePath_Destroy((void *)name);
    dir_error = rc ? "HFS catalog lookup" : "invalid folder or entry count";
    dir_code = rc;
    if (rc || !(info[HfsCatalogInfo_attributes] & 0x10)) return 0;

    dir->catalog = (uint8_t *)disk + HfsVolume_catalog;
    dir->folder = RV_FIELD(info, HfsCatalogInfo_id, uint32_t);
    dir->count = RV_FIELD(info, HfsCatalogInfo_valence, uint16_t);
    dir->index = 0;
    return dir->folder && dir->count < HFS_INDEX_LIMIT;
}

static struct search *open_folder(const char *path, int hidden)
{
    struct path p;
    dir_code = 0;
    dir_error = "path too long";
    if (!disk_path(&p, path)) return NULL;
    dir_error = "directory allocation failed";

    struct search *dir = rv_alloc(sync_self, sizeof *dir);
    if (!dir) return NULL;
    dir->hidden = hidden;
    void *disk = lock_disk(dir->lock);
    dir_error = "unsupported volume";
    dir->volume = filesystem(disk);
    if (dir->volume == FAT_VOLUME && open_fat(&dir->fat, disk, &p)) return dir;
    if (dir->volume == HFS_VOLUME && open_hfs(&dir->hfs, disk, p.name)) return dir;

    unlock_disk(dir->lock);
    rv_free(sync_self, dir);
    return NULL;
}

void *ls_opendir(const char *path) { return open_folder(path, 0); }

/* Fat_FindNext ends a listing the same way after the last entry and after a
 * failed read. Look at the place where it stopped: a zero entry ends a folder,
 * or the last cluster of its chain does when the entries fill it. */
static int fat_complete(const struct fat_search *dir)
{
    enum { SECTOR = 512, ENTRY = 32, CHAIN_END = 0x0ffffff8, CHAIN_MASK = 0x0fffffff };
    static _Alignas(32) uint8_t data[SECTOR];
    const uint8_t *at = RV_FIELD(dir->record, FatSearch_entry, const uint8_t *);
    if (!at) return 0;
    void *volume = RV_FIELD(at, FatIterator_volume, void *);
    uint32_t drive = RV_FIELD(dir->record, FatSearch_drive, uint32_t);
    uint32_t sector = RV_FIELD(at, FatIterator_sector, uint32_t);
    uint32_t index = RV_FIELD(at, FatIterator_index, uint32_t);
    int complete;
    Fat_LockDrive(drive);
    if (index < SECTOR / ENTRY)
        complete = Fat_ReadSectors(drive, sector, data, 1, 0) && !data[index * ENTRY];
    else {
        uint32_t cluster = Fat_SectorToCluster(volume, sector), next;
        complete = cluster && Fat_GetFatEntry(volume, cluster, &next) &&
                   (next & CHAIN_MASK) >= CHAIN_END;
    }
    Fat_UnlockDrive(drive);
    return complete;
}

static int read_fat(struct fat_search *dir, struct ls_dirent *entry, int hidden)
{
    while (dir->available || Fat_FindNext(dir->record)) {
        dir->available = 0;
        uint8_t *r = dir->record;
        uint8_t attr = r[FatSearch_attributes];
        if (attr & (hidden ? 0x08 : 0x0e)) continue;
        entry->name = (const char *)r + FatSearch_name;
        entry->is_dir = !!(attr & 0x10);
        uint16_t date, time;
        memcpy(&time, r + FatSearch_time, 2);
        memcpy(&date, r + FatSearch_date, 2);
        memcpy(&entry->size, r + FatSearch_size, 4);
        entry->mtime = fs_dos_mktime(date, time);
        return 1;
    }
    dir_error = "FAT listing ended early";
    return fat_complete(dir) ? 0 : -1;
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
    while (dir->volume == FAT_VOLUME && read_fat(&dir->fat, &e, 0) > 0) {
        if (e.is_dir || e.size != size || strcmp(e.name, leaf)) continue;
        const char *base = (const char *)dir->fat.record + FatSearch_short_name;
        const char *ext = (const char *)dir->fat.record + FatSearch_extension;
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
static int read_hfs(struct hfs_search *dir, struct ls_dirent *entry, int hidden)
{
    uint8_t *r = dir->record;
    for (;;) {
        /* Long UTF-8 names belong to the record until the next read or close. */
        if (dir->index) CatalogRecord_Destroy(r);
        CatalogRecord_Init(r);
        uint32_t id;
        uint16_t kind;
        dir->index++;
        int rc = Catalog_ReadFolderEntry(dir->catalog, dir->folder, dir->index, r, &id, &kind);
        dir_code = rc;
        dir_error = "HFS catalog read or inconsistent record";
        if (dir->index > dir->count) return rc == HFS_END ? 0 : -1;
        if (rc || RV_FIELD(r, CatalogRecord_parent, uint32_t) != dir->folder) return -1;

        uint16_t type = RV_FIELD(r, CatalogRecord_kind, uint16_t);
        if (type != 1 && type != 2) return -1;
        if (!hidden && RV_FIELD(r, CatalogRecord_finder_flags, uint16_t) & 0x4000)
            continue; /* Finder invisible */

        const char *name = RV_FIELD(r, CatalogRecord_name, const char *);
        if (!name || !*name) return -1;
        if (!usable_name(name)) continue;

        /* OSOS file handles expose only the low word of the data fork length. */
        if (!hidden && type == 2 && RV_FIELD(r, CatalogRecord_data_length_high, uint32_t))
            continue;

        entry->name = name;
        entry->is_dir = type == 1;
        entry->size = entry->is_dir ? 0 : RV_FIELD(r, CatalogRecord_data_length, uint32_t);
        entry->mtime = RV_FIELD(r, CatalogRecord_modify_date, uint32_t) - LS_MAC_EPOCH;
        return 1;
    }
}

int ls_readdir(void *handle, struct ls_dirent *entry)
{
    struct search *dir = handle;
    if (dir->volume == HFS_VOLUME) return read_hfs(&dir->hfs, entry, dir->hidden);
    return read_fat(&dir->fat, entry, dir->hidden);
}

void ls_closedir(void *handle)
{
    struct search *dir = handle;
    if (dir->volume == HFS_VOLUME) {
        if (dir->hfs.index) CatalogRecord_Destroy(dir->hfs.record);
    } else {
        Fat_CloseSearch(dir->fat.record);
    }
    unlock_disk(dir->lock);
    rv_free(sync_self, dir);
}

static int same_name(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

/* OSOS reports a failed read during a lookup as "not found". Take a file for
 * absent only when a complete listing of its folder lacks it, or its folder is
 * absent the same way. For ASCII names below a folder of the disk. */
int ls_absent(const char *path)
{
    char parent[sizeof ((struct path *)0)->name];
    size_t length = strlen(path);
    if (length >= sizeof parent) return 0;
    memcpy(parent, path, length + 1);
    char *leaf = parent + length;
    while (leaf > parent && *leaf != '/') leaf--;
    if (leaf == parent) return 0;
    *leaf++ = 0;
    struct search *dir = open_folder(parent, 1);
    if (!dir) return ls_absent(parent);
    struct ls_dirent e;
    int entry;
    while ((entry = ls_readdir(dir, &e)) > 0)
        if (same_name(e.name, leaf)) break;
    ls_closedir(dir);
    return !entry;
}

uint32_t sync_time(void)
{
    enum { YEAR_2009 = 1230768000 };  /* for a clock that was never set */
    _Alignas(4) uint8_t date[DateTime_bytes] = {0};
    RTC_ReadDateTime((struct DateTime *)date);
    int now = DateTime_ToUnixSeconds(date, 0);
    return now ? now : YEAR_2009;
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
