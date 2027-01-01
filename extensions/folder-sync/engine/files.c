// SPDX-License-Identifier: GPL-3.0-only
#include "files.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

#define ITUNES "/iPod_Control/iTunes/"
const char *const library_paths[LIBRARY_FILES] = {
    [FILE_LIBRARY] = ITUNES "iTunesDB",
    [FILE_NEW] = ITUNES "iTunesDB.rfs-new",
    [FILE_OLD] = ITUNES "iTunesDB.rfs-old",
    [FILE_PLAYS] = ITUNES "Play Counts",
    [FILE_PENDING] = ITUNES "Play Counts.rfs-pending",
    [FILE_ROWS] = ITUNES "iTunesDB.rfs-rows",
};

struct legacy_path {
    _Alignas(4) unsigned char bytes[LegacyPath_bytes];
};

static enum opened stat_file(const char *path, struct legacy_path *legacy)
{
    _Alignas(8) unsigned char stat[FileStat_bytes];
    if (LegacyPath_InitUtf8(FileVolume_Disk, path, legacy->bytes)) {
        return OPEN_FAILED;
    }
    int error = File_GetStat(legacy->bytes, stat, NULL);
    if (error) {
        return (uint32_t)error == FileError_NotFound ? OPEN_MISSING : OPEN_FAILED;
    }
    return stat[FileStat_is_folder] ? OPEN_FAILED : OPENED;
}

static enum opened open_path(struct disk_file *f, struct legacy_path *path, int mode)
{
    *f = (struct disk_file){0};
    int error = File_OpenLegacyPath(path->bytes, FileFork_Data, mode, &f->handle);
    if (error) {
        f->handle = NULL;
        return (uint32_t)error == FileError_NotFound ? OPEN_MISSING : OPEN_FAILED;
    }
    /* A call that found no file also returns zero. */
    if (!FileHandle_IsOpen(f->handle) || File_GetLegacyHandleSize(f->handle, &f->size)) {
        disk_close(f);
        return OPEN_FAILED;
    }
    return OPENED;
}

enum opened disk_open(struct disk_file *f, const char *path)
{
    struct legacy_path legacy;
    enum opened there = stat_file(path, &legacy);
    f->handle = NULL;
    return there == OPENED ? open_path(f, &legacy, FileOpenMode_Read) : there;
}

enum opened disk_create(struct disk_file *f, const char *path)
{
    struct legacy_path legacy;
    f->handle = NULL;
    return stat_file(path, &legacy) == OPEN_MISSING &&
                   open_path(f, &legacy, FileOpenMode_Read | FileOpenMode_Write) == OPENED
               ? OPENED
               : OPEN_FAILED;
}

void disk_close(struct disk_file *f)
{
    if (f->handle) {
        File_CloseLegacyHandle(f->handle);
        f->handle = NULL;
    }
}

static int seek(struct disk_file *f, uint32_t at)
{
    if (at != f->at && File_SeekLegacyHandle(f->handle, at)) {
        f->at = UINT32_MAX;
        return 1;
    }
    f->at = at;
    return 0;
}

static int read_file(void *handle, uint32_t at, void *out, uint32_t bytes)
{
    struct disk_file *f = handle;
    uint32_t got = 0;
    /* A long read comes from the disk, past the sector the handle holds back. */
    if (f->unsaved && FileHandle_Flush(f->handle)) {
        return 1;
    }
    f->unsaved = 0;
    if (seek(f, at) || File_ReadLegacyHandle(f->handle, out, bytes, 0, &got) || got != bytes) {
        f->at = UINT32_MAX;
        return 1;
    }
    f->at += bytes;
    return 0;
}

static int write_file(void *handle, uint32_t at, const void *data, uint32_t bytes)
{
    struct disk_file *f = handle;
    uint32_t put = 0;
    f->unsaved = 1;
    if (seek(f, at) || File_WriteLegacyHandle(f->handle, data, bytes, 0, &put) || put != bytes) {
        f->at = UINT32_MAX;
        return 1;
    }
    f->at += bytes;
    if (f->at > f->size) {
        f->size = f->at;
    }
    return 0;
}

struct source disk_source(struct disk_file *f)
{
    return (struct source){f, f->size, read_file};
}

struct file_out disk_out(struct disk_file *f)
{
    return (struct file_out){f, write_file};
}

static int list(void *handle, uint32_t *present)
{
    (void)handle;
    struct legacy_path path;
    *present = 0;
    for (int i = 0; i < LIBRARY_FILES; i++) {
        enum opened there = stat_file(library_paths[i], &path);
        if (there == OPEN_FAILED) {
            return 1;
        }
        *present |= (uint32_t)(there == OPENED) << i;
    }
    return 0;
}

enum opened disk_there(const char *path)
{
    struct legacy_path legacy;
    return stat_file(path, &legacy);
}

int disk_rename(const char *from, const char *to)
{
    _Alignas(8) unsigned char names[2][NativePath_bytes];
    /* The new name comes without its folder. */
    const char *name = to;
    for (const char *p = to; *p; p++) {
        name = *p == '/' ? p + 1 : name;
    }
    struct NativePath *a = NativePath_InitUtf8((void *)names[0], from);
    struct NativePath *b = NativePath_InitUtf8((void *)names[1], name);
    int error = File_RenameNativePaths(a, b, FileVolume_Disk);
    NativePath_Destroy(b);
    NativePath_Destroy(a);
    disk_settle();
    return error;
}

int disk_delete(const char *path)
{
    struct legacy_path legacy;
    return LegacyPath_InitUtf8(FileVolume_Disk, path, legacy.bytes) || File_DeleteLegacyPath(legacy.bytes);
}

int disk_folder(const char *path)
{
    _Alignas(8) unsigned char stat[FileStat_bytes];
    struct legacy_path legacy;
    if (LegacyPath_InitUtf8(FileVolume_Disk, path, legacy.bytes)) {
        return 1;
    }
    return File_GetStat(legacy.bytes, stat, NULL) || !stat[FileStat_is_folder]
               ? Directory_CreateWithParents(path, FileVolume_Disk)
               : 0;
}

static int move(void *handle, enum library_file from, enum library_file to)
{
    (void)handle;
    return disk_rename(library_paths[from], library_paths[to]);
}

static int delete(void *handle, enum library_file file)
{
    (void)handle;
    return disk_delete(library_paths[file]);
}

struct library_folder disk_library(void)
{
    return (struct library_folder){NULL, list, move, delete};
}

void disk_settle(void)
{
    void *disk = DiskDevice_Get(FileVolume_Disk);
    if (disk) {
        DiskDevice_FlushCache(disk);
    }
}
