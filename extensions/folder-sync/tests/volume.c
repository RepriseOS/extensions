/* SPDX-License-Identifier: GPL-3.0-only */
#include "../port.h"
#include "osos-2.0.5.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

rv_extension_handle sync_self;
_Static_assert(FatSearch_bytes == 0x248, "FAT search record");
_Static_assert(CatalogRecord_bytes == 0x238, "HFS catalog record");
static _Alignas(8) uint8_t volume[1024];
static int locks, records, flushes, flush_error, fat_closed;
static uint16_t children, fail_at;
static int failure;
static const char *path_text;

void *rv_alloc(rv_extension_handle self, uint32_t bytes)
{
    assert(self == sync_self);
    return malloc(bytes);
}

void rv_free(rv_extension_handle self, void *block)
{
    assert(self == sync_self);
    free(block);
}

static void mount_disk(void) {}

static void *lock_disk(uint32_t *lock)
{
    assert(!locks);
    locks++;
    *lock = 123;
    return volume;
}

static void unlock_disk(uint32_t *lock)
{
    assert(locks == 1 && *lock == 123 && !records);
    locks--;
}

static int flush_disk(void *disk)
{
    assert(locks && disk == volume);
    flushes++;
    return flush_error;
}

struct NativePath *NativePath_InitUtf8(struct NativePath *path, const char *text)
{
    assert(path && !path_text);
    path_text = text;
    return path;
}

struct NativePath *NativePath_Destroy(struct NativePath *path)
{
    assert(path_text);
    path_text = NULL;
    return path;
}

char *NativeString_GetUtf8(struct NativeString *path)
{
    assert(path);
    return (char *)path_text;
}

int HfsVolume_GetInfo(void *disk, struct NativeString *path, void *out)
{
    uint8_t *info = out;
    assert(locks && disk == volume && path);
    assert(!memcmp(info + 18, "\0\0\0\0", 4));
    if (strcmp(path_text, "Music\\Album")) return 7;
    info[30] = 0x10;
    RV_FIELD(info, 48, uint32_t) = 12345;
    RV_FIELD(info, 52, uint16_t) = children;
    return 0;
}

void *CatalogRecord_Init(void *record)
{
    assert(!records);
    records++;
    memset(record, 0, CatalogRecord_bytes);
    return record;
}

void *CatalogRecord_Destroy(void *record)
{
    assert(records == 1);
    records--;
    free(RV_FIELD(record, 528, char *));
    return record;
}

static const char song[] = "Cafe\u0301 - 日本語 - a long catalog name.flac";
static const char *names[] = {
    "Hidden", "._ignored", "bad:name", "bad\\name", "Disc 1", song, "oversized.m4v"
};

int Catalog_ReadFolderEntry(void *catalog, uint32_t folder, uint16_t index,
                            void *record, uint32_t *id, uint16_t *type)
{
    assert(locks && records && catalog == volume + 536);
    assert(folder == 12345 && index && id && type);
    if (index == fail_at) return failure;
    if (index > sizeof names / sizeof *names) return 48;

    const char *name = names[index - 1];
    size_t bytes = strlen(name) + 1;
    RV_FIELD(record, 528, char *) = memcpy(malloc(bytes), name, bytes);
    RV_FIELD(record, 524, uint32_t) = folder;
    RV_FIELD(record, 0, uint16_t) = index == 5 ? 1 : 2;
    RV_FIELD(record, 56, uint16_t) = index == 1 ? 0x4000 : 0;
    RV_FIELD(record, 88, uint32_t) = 9876543;
    RV_FIELD(record, 92, uint32_t) = index == 7;
    RV_FIELD(record, 16, uint32_t) = 3782844801u;
    return 0;
}

void FatVolume_ToDrivePath(void *disk, struct NativeString *path)
{
    assert(disk == volume && path && locks);
}

static int playlist_entry, fat_attributes;
/* Where a FAT listing stops: the iterator, and the disk below it. */
static _Alignas(8) uint8_t iterator[FatIterator_bytes + 4];
static int sector_error, table_error, no_cluster, no_entry, no_folder;
static uint8_t end_mark;
static uint32_t next_cluster;

static void stop_at(uint32_t sector, uint32_t index)
{
    RV_FIELD(iterator, FatIterator_volume, void *) = volume;
    RV_FIELD(iterator, FatIterator_sector, uint32_t) = sector;
    RV_FIELD(iterator, FatIterator_index, uint32_t) = index;
}

static int drive_locks;
void Fat_LockDrive(uint32_t drive) { assert(!drive && !drive_locks++); }
void Fat_UnlockDrive(uint32_t drive) { assert(!drive && !--drive_locks); }

int Fat_ReadSectors(uint32_t drive, uint32_t sector, void *buffer, uint32_t count, uint32_t flags)
{
    assert(drive_locks && !drive && sector == 77 && count == 1 && !flags);
    memset(buffer, 0xff, 512);
    ((uint8_t *)buffer)[5 * 32] = ((uint8_t *)buffer)[15 * 32] = end_mark;
    return !sector_error;
}

uint32_t Fat_SectorToCluster(void *disk, uint32_t sector)
{
    assert(drive_locks && disk == volume && sector == 77);
    return no_cluster ? 0 : 9;
}

int Fat_GetFatEntry(void *disk, uint32_t cluster, uint32_t *entry)
{
    assert(drive_locks && disk == volume && (cluster == 9 || no_cluster));
    *entry = next_cluster;
    return !table_error;
}

int Fat_FindFirst(void *out, const char *pattern)
{
    uint8_t *record = out;
    if (no_folder) return 0;
    assert(!strcmp(pattern, "Music\\Album\\*.*"));
    memset(record, 0, FatSearch_bytes);
    if (playlist_entry) {
        memcpy(record, playlist_entry == 2 ? "LUNCH~1 \0M3U" : "ZABRIS~2\0M3U", 13);
        memcpy(record + 13, " Zabriskie Point.m3u", sizeof " Zabriskie Point.m3u");
    } else memcpy(record + 13, "Test.wav", 9);
    record[0x124] = 123;
    record[0x120] = 0x21; /* 1980-01-01 */
    record[FatSearch_attributes] = fat_attributes;
    RV_FIELD(record, FatSearch_entry, void *) = no_entry ? NULL : iterator;
    return 1;
}

int Fat_FindNext(void *record)
{
    assert(record && locks);
    return 0;
}

void Fat_CloseSearch(void *record)
{
    assert(record && locks);
    fat_closed++;
}

#include "../port.c"

int main(void)
{
    struct ls_dirent e;
    const char *path = "/Music/Album";
    assert(!sync_mount() && !ls_opendir(path) && sync_flush() && !flushes);
    RV_FIELD(volume, 0, uint32_t) = ADDR_HfsVolume_vtable;
    RV_FIELD(volume, 538, uint16_t) = 0x4244;
    assert(!sync_mount() && !ls_opendir(path) && sync_flush() && !flushes);
    RV_FIELD(volume, 538, uint16_t) = 0x482b;
    assert(sync_mount() && !sync_flush() && flushes == 1);
    assert(!strcmp(sync_filesystem(), "HFS+"));
    flush_error = 7;
    assert(sync_flush() == 7 && flushes == 2);
    assert(!ls_opendir("/Missing"));

    children = 0x7fff;
    assert(!ls_opendir(path));
    children = 7;
    void *dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == 1);
    assert(e.is_dir && !strcmp(e.name, "Disc 1") && !e.size);
    assert(ls_readdir(dir, &e) == 1 && !e.is_dir && !strcmp(e.name, song));
    assert(e.size == 9876543 && e.mtime == 1700000001);
    assert(ls_readdir(dir, &e) == 0);
    ls_closedir(dir);

    dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == 1 && ls_readdir(dir, &e) == 1);
    ls_closedir(dir);

    fail_at = 6;
    for (int i = 0; i < 2; i++) {
        failure = i ? 48 : -36;
        dir = ls_opendir(path);
        assert(dir && ls_readdir(dir, &e) == 1 && ls_readdir(dir, &e) == -1);
        int code;
        assert(sync_dir_error(&code) && code == failure);
        ls_closedir(dir);
    }
    children = 0;
    fail_at = 1;
    dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == 0);
    ls_closedir(dir);
    fail_at = 0;
    dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == -1);
    ls_closedir(dir);

    RV_FIELD(volume, 0, uint32_t) = ADDR_FatVolume_vtable;
    flush_error = 0;
    assert(sync_mount() && !sync_flush() && flushes == 3);
    assert(!strcmp(sync_filesystem(), "FAT32"));
    stop_at(77, 5);
    dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == 1 && !strcmp(e.name, "Test.wav"));
    assert(e.size == 123 && e.mtime == 315532800 && !e.is_dir);
    assert(ls_readdir(dir, &e) == 0);
    ls_closedir(dir);
    /* A failed read ends a listing like the last entry does. */
    static const struct { uint32_t index; int sector_error, table_error; uint8_t mark; uint32_t next; int end; }
    ends[] = {
        {5, 1, 0, 0, 0, -1}, {5, 0, 0, 'A', 0, -1}, {5, 0, 0, 0, 0, 0}, {15, 0, 0, 0, 0, 0},
        {15, 0, 0, 'A', 0x0fffffff, -1},
        {16, 0, 0, 0, 0x0fffffff, 0}, {16, 0, 0, 0, 0xfffffff8, 0},
        {16, 0, 1, 0, 0x0fffffff, -1}, {16, 0, 0, 0, 10, -1},
    };
    for (unsigned i = 0; i < sizeof ends / sizeof *ends; i++) {
        stop_at(77, ends[i].index);
        sector_error = ends[i].sector_error;
        table_error = ends[i].table_error;
        end_mark = ends[i].mark;
        next_cluster = ends[i].next;
        dir = ls_opendir(path);
        assert(dir && ls_readdir(dir, &e) == 1 && ls_readdir(dir, &e) == ends[i].end);
        ls_closedir(dir);
        assert(!ls_absent("/Music/Album/test.WAV"));
        assert(ls_absent("/Music/Album/Other.wav") == !ends[i].end);
    }
    /* No place to look at, and a sector outside the clusters. */
    for (int i = 0; i < 2; i++) {
        no_entry = !i;
        no_cluster = i;
        stop_at(77, 16);
        next_cluster = 0x0fffffff;
        assert(!ls_absent("/Music/Album/Other.wav"));
    }
    no_entry = no_cluster = 0;
    /* Folders that do not open confirm nothing. */
    no_folder = 1;
    assert(!ls_absent("/Music/Album/Other.wav"));
    no_folder = 0;
    stop_at(77, 5);
    end_mark = 0;
    /* A hidden file is not listed, and not absent either. */
    fat_attributes = 0x02;
    dir = ls_opendir(path);
    assert(dir && !ls_readdir(dir, &e));
    ls_closedir(dir);
    assert(!ls_absent("/Music/Album/Test.wav"));
    fat_attributes = 0;
    assert(!ls_absent("/Music") && !drive_locks);
    fat_closed = 1;
    assert(!records && !locks && !path_text);
    playlist_entry = 1;
    char playlist[64] = "/Music/Album/ Zabriskie Point.m3u";
    assert(!sync_playlist_alias(playlist, sizeof playlist, 124));
    assert(!sync_playlist_alias(playlist, 16, 123));
    assert(!strcmp(playlist, "/Music/Album/ Zabriskie Point.m3u"));
    assert(sync_playlist_alias(playlist, sizeof playlist, 123));
    assert(!strcmp(playlist, "/Music/Album/ZABRIS~2.M3U"));
    assert(!sync_playlist_alias(playlist, sizeof playlist, 123));
    playlist_entry = 2;
    strcpy(playlist, "/Music/Album/ Zabriskie Point.m3u");
    assert(sync_playlist_alias(playlist, sizeof playlist, 123));
    assert(!strcmp(playlist, "/Music/Album/LUNCH~1.M3U"));
    assert(fat_closed == 5 && !locks && !path_text);
}
