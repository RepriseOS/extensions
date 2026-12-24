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

static int playlist_entry;
int Fat_FindFirst(void *out, const char *pattern)
{
    uint8_t *record = out;
    assert(!strcmp(pattern, "Music\\Album\\*.*"));
    memset(record, 0, FatSearch_bytes);
    if (playlist_entry) {
        memcpy(record, playlist_entry == 2 ? "LUNCH~1 \0M3U" : "ZABRIS~2\0M3U", 13);
        memcpy(record + 13, " Zabriskie Point.m3u", sizeof " Zabriskie Point.m3u");
    } else memcpy(record + 13, "Test.wav", 9);
    record[0x124] = 123;
    record[0x120] = 0x21; /* 1980-01-01 */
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

static char lfn[256];

uint32_t rv_hook_next(const void *next, uint32_t dst, uint32_t capacity,
                      uint32_t entries, uint32_t slots, uint32_t e, uint32_t f)
{
    assert(next == lfn && dst == (uint32_t)(uintptr_t)(lfn + strlen(lfn)));
    assert(capacity == sizeof lfn - strlen(lfn));
    assert(entries == 123 && slots == 2 && !e && !f);
    return 17;
}

static void check_split_name(const char *prefix, unsigned slots)
{
    strcpy(lfn, prefix);
    unsigned offset = slots * 13;
    assert(sync_fat_lfn_continue(lfn + offset, sizeof lfn - offset, 123, 2, lfn) == 17);
}

int main(void)
{
    check_split_name("Cafe-piano-mi", 1);
    check_split_name("Café-piano-mi", 1);
    check_split_name("東京音楽-Piano-Te", 1);
    check_split_name("01 - Demo Mix" " Café Étude -" " Orchestra Li", 3);
    memset(lfn, 'x', sizeof lfn);
    lfn[252] = 0;
    assert(sync_fat_lfn_continue(lfn + 208, 48, 123, 2, lfn) ==
           (uint32_t)(uintptr_t)(lfn + 252));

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
    dir = ls_opendir(path);
    assert(dir && ls_readdir(dir, &e) == 1 && !strcmp(e.name, "Test.wav"));
    assert(e.size == 123 && e.mtime == 315532800 && !e.is_dir);
    assert(ls_readdir(dir, &e) == 0);
    ls_closedir(dir);
    assert(fat_closed == 1 && !records && !locks && !path_text);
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
