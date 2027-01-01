// SPDX-License-Identifier: GPL-3.0-only
/* test_folders OLD NEW: a disk whose volume goes from OLD to NEW while a
 * computer has it, with every allocation, read and cache write failing once. */
#include "folders.h"
#include "osos-2.0.5.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCK = 4096, FIRMWARE = 5 };

struct rv_file {
    unsigned char *data;
    uint32_t size, position;
    int open;
};
static struct rv_file cache;
static unsigned char *volumes[2], *volume, table[BLOCK], inner[BLOCK];
static uint32_t blocks, nested;
static uint32_t saves;
static uint32_t calls, fail, live; /* the fallible call that fails, 0 for none */

static int fails(void)
{
    return ++calls == fail;
}

void *rv_alloc(rv_extension_handle owner, uint32_t bytes)
{
    (void)owner;
    if (fails()) {
        return NULL;
    }
    live++;
    return calloc(1, bytes);
}

void rv_free(rv_extension_handle owner, void *p)
{
    (void)owner;
    assert(p && live--);
    free(p);
}

int rv_media_library_step_stop(void)
{
    return fails();
}

/* ---- A disk that a Mac formatted ---- */

struct item {
    uint32_t parent, id, kind, size, modified;
    const char *name;
};

static const struct item *items;
static unsigned char mac_header[512], mac_map[2][BLOCK];
static _Alignas(8) unsigned char driver[1024];
static int mac, access_open, record_open;

enum { MAC_VOLUME = 2, MAC_CATALOG = 9 }; /* blocks */

void *VolumeAccess_Init(void *access, uint32_t index)
{
    assert(!access_open++ && !index);
    memset(access, 0, 16);
    return access;
}

void *VolumeAccess_Destroy(void *access)
{
    assert(access_open-- == 1 && !record_open);
    return access;
}

void *FileVolumeRef_GetFileSystem(void *access, int check)
{
    assert(access && check);
    return mac && !fails() ? driver : NULL;
}

int FileVolume_ReadSectors(void *of, uint32_t sector, uint32_t count, void *out, uint32_t flags)
{
    (void)of;
    assert(mac && sector == 2 && count == 1 && !flags);
    memcpy(out, mac_header, 512);
    return fails();
}

void *CatalogRecord_Init(void *record)
{
    assert(!record_open++);
    memset(record, 0, CatalogRecord_bytes);
    return record;
}

void *CatalogRecord_Destroy(void *record)
{
    assert(record_open-- == 1);
    return record;
}

int Catalog_ReadFolderEntry(void *catalog, uint32_t folder, uint16_t index, void *record, uint32_t *id,
                            uint16_t *kind)
{
    assert(access_open && catalog == driver + HfsVolume_catalog && index && id && kind);
    if (fails()) {
        return calls % 2 ? 0x30 : -36; /* the end, or an error */
    }
    for (const struct item *i = items; i->name; i++) {
        if (i->parent == folder && !--index) {
            RV_FIELD(record, CatalogRecord_kind, uint16_t) = (uint16_t)i->kind;
            RV_FIELD(record, CatalogRecord_id, uint32_t) = i->id;
            RV_FIELD(record, CatalogRecord_data_length, uint32_t) = i->size;
            RV_FIELD(record, CatalogRecord_modify_date, uint32_t) = i->modified;
            RV_FIELD(record, CatalogRecord_name, const char *) = i->name;
            return 0;
        }
    }
    return 0x30;
}

static const char *path_text;

struct NativePath *NativePath_InitUtf8(struct NativePath *path, const char *text)
{
    path_text = text;
    return path;
}

struct NativePath *NativePath_Destroy(struct NativePath *path)
{
    return path;
}

int HfsVolume_GetInfo(void *of, struct NativeString *path, void *out)
{
    assert(of == driver && path);
    const struct item *found = NULL;
    uint32_t parent = 2;
    for (const char *p = path_text; *p; parent = found->id) {
        size_t n = strcspn(p, "\\");
        found = NULL;
        for (const struct item *i = items; i->name && !found; i++) {
            found = i->parent == parent && strlen(i->name) == n && !memcmp(i->name, p, n) ? i : NULL;
        }
        if (!found || fails()) {
            return 7;
        }
        p += p[n] ? n + 1 : n;
    }
    uint16_t count = 0;
    for (const struct item *i = items; i->name; i++) {
        count += i->parent == parent;
    }
    ((unsigned char *)out)[HfsCatalogInfo_attributes] = 0x10;
    RV_FIELD(out, HfsCatalogInfo_id, uint32_t) = parent;
    RV_FIELD(out, HfsCatalogInfo_valence, uint16_t) = count;
    return 0;
}

static void put_big(unsigned char *p, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (unsigned char)(value >> (24 - 8 * i));
    }
}

void *Fat_GetDrive(uint32_t drive)
{
    return drive || fails() ? NULL : table;
}

int Fat_ReadSectors(uint32_t drive, uint32_t sector, void *out, uint32_t count, uint32_t flags)
{
    assert(!drive && !flags && sector + count <= blocks * 8);
    if (fails()) {
        return 0;
    }
    memcpy(out, volume + sector * 512, count * 512);
    return 1;
}

int Disk_ReadBlocks(void *out, uint32_t block, uint32_t count)
{
    assert(count == 1);
    if (fails()) {
        return 1;
    }
    if (mac && block >= FIRMWARE) {
        assert(block <= FIRMWARE + MAC_VOLUME);
        memset(out, 0, BLOCK);
        if (block == FIRMWARE + MAC_VOLUME) {
            memcpy((char *)out + 1024, mac_header, 512);
        } else {
            memcpy(out, mac_map[block - FIRMWARE], BLOCK);
        }
        return 0;
    }
    const unsigned char *from = block == 0                    ? table
                                : nested && block == FIRMWARE ? inner
                                : block >= FIRMWARE + nested  ? volume + (block - FIRMWARE - nested) * BLOCK
                                                              : NULL;
    if (!from || block >= FIRMWARE + nested + blocks) {
        return 1;
    }
    memcpy(out, from, BLOCK);
    return 0;
}

uint32_t Clock_GetMicroseconds(void)
{
    static uint32_t now;
    return now += 1000;
}

int rv_cache_open(rv_extension_handle owner, const char *name, enum rv_file_mode mode, struct rv_file **out)
{
    assert(!owner && !strcmp(name, "folders.fst") && !cache.open);
    if (fails() || (mode == RV_FILE_READ && !cache.data)) {
        return RV_NOT_FOUND;
    }
    cache.open = 1;
    cache.position = 0;
    *out = &cache;
    return RV_OK;
}

int rv_cache_delete(rv_extension_handle owner, const char *name)
{
    assert(!owner && name && !cache.open);
    if (fails()) {
        return RV_NOT_FOUND;
    }
    free(cache.data);
    cache.data = NULL;
    cache.size = 0;
    return RV_OK;
}

int rv_file_size(rv_extension_handle owner, struct rv_file *f, uint32_t *bytes)
{
    assert(!owner && f->open);
    *bytes = f->size;
    return fails() ? RV_NOT_FOUND : RV_OK;
}

int rv_file_read(rv_extension_handle owner, struct rv_file *f, void *out, uint32_t n, uint32_t *got)
{
    assert(!owner && f->open);
    if (fails()) {
        return RV_NOT_FOUND;
    }
    *got = n < f->size - f->position ? n : f->size - f->position;
    memcpy(out, f->data + f->position, *got);
    f->position += *got;
    return RV_OK;
}

int rv_file_write(rv_extension_handle owner, struct rv_file *f, const void *data, uint32_t n)
{
    assert(!owner && f->open);
    int bad = fails();
    saves++;
    n = bad ? n / 2 : n; /* a full disk keeps the first part */
    if (f->position + n > f->size) {
        f->data = realloc(f->data, f->position + n);
        f->size = f->position + n;
    }
    memcpy(f->data + f->position, data, n);
    f->position += n;
    return bad ? RV_NOT_FOUND : RV_OK;
}

void rv_file_close(rv_extension_handle owner, struct rv_file *f)
{
    assert(!owner && f->open);
    f->open = 0;
}

static void put(unsigned char *p, uint32_t value)
{
    memcpy(p, &value, 4);
}

static void computer(struct folders_watch *w, uint32_t block, uint32_t count)
{
    uint8_t cbw[31] = {0};
    block += nested;
    cbw[15] = 0x2a;
    for (int i = 0; i < 4; i++) {
        cbw[17 + i] = (uint8_t)(block >> (24 - 8 * i));
    }
    cbw[22] = (uint8_t)(count >> 8);
    cbw[23] = (uint8_t)count;
    folders_command(w, cbw);
}

static void write_new(struct folders_watch *w)
{
    volume = volumes[1];
    for (uint32_t i = 0; i < blocks; i++) {
        if (memcmp(volumes[0] + i * BLOCK, volumes[1] + i * BLOCK, BLOCK)) {
            computer(w, i, 1);
        }
    }
}

static enum folders_state check(struct folders_watch *w, uint32_t rules, int all, int commit)
{
    struct folders now;
    enum folders_state state = folders_check(NULL, w, rules, all, &now);
    assert(state == FOLDERS_CHANGED || (all && state == FOLDERS_SAME) || !now.memory);
    if (state == FOLDERS_CHANGED && commit) {
        folders_commit(NULL, w, rules, &now, NULL);
    }
    folders_free(NULL, &now);
    assert(!live && !cache.open);
    return state;
}

static struct folders_watch start(void)
{
    struct folders_watch w = {0};
    fail = 0;
    volume = volumes[0];
    rv_cache_delete(NULL, "");
    assert(check(&w, 1, 0, 1) == FOLDERS_CHANGED && w.stamp);
    assert(check(&w, 1, 0, 1) == FOLDERS_SAME);
    return w;
}

/* Every folder is listed when the catalog changed, and none otherwise. */
static unsigned mac_disk(void)
{
    enum { FOLDER = 1, FILE_KIND = 2 };
    static const struct item before[] =
        {
            {2, 16, FOLDER, 0, 0, ".Trashes"},
            {2, 17, FOLDER, 0, 0, "Music"},
            {17, 18, FOLDER, 0, 0, "Album"},
            {18, 19, FILE_KIND, 1000, 3782844801u, "Song.mp3"},
            {18, 20, FILE_KIND, 1000, 3782844801u, "bad:name.mp3"},
            {0, 0, 0, 0, 0, NULL},
        },
                             after[] = {
                                 {2, 16, FOLDER, 0, 0, ".Trashes"},
                                 {2, 17, FOLDER, 0, 0, "Music"},
                                 {17, 18, FOLDER, 0, 0, "Album"},
                                 {18, 19, FILE_KIND, 1000, 3782844801u, "Song.mp3"},
                                 {18, 20, FILE_KIND, 1000, 3782844801u, "bad:name.mp3"},
                                 {18, 21, FILE_KIND, 5, 3782844801u, "New.mp3"},
                                 {0, 0, 0, 0, 0, NULL},
                             };
    mac = 1;
    RV_FIELD(driver, 0, uint32_t) = (uint32_t)ADDR_HfsVolume_vtable;
    driver[HfsVolume_mounted] = 1;
    RV_FIELD(driver, HfsVolume_catalog + HfsCatalog_signature, uint16_t) = Hfs_PlusSignature;
    memcpy(mac_header, "H+", 2);
    put_big(mac_header + 40, BLOCK);
    put_big(mac_header + 272 + 12, 3);
    put_big(mac_header + 272 + 16, MAC_CATALOG);
    put_big(mac_header + 272 + 20, 3);
    memcpy(mac_map[0], "ER\x10", 3);
    memcpy(mac_map[1], "PM", 2);
    put_big(mac_map[1] + 4, 1);
    put_big(mac_map[1] + 8, MAC_VOLUME);
    memcpy(mac_map[1] + 48, "Apple_HFS", 10);
    nested = 0;
    unsigned points = 0;
    for (int last = 0; !last; points++) {
        items = before;
        fail = 0;
        struct folders_watch w = start();
        calls = 0;
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME);
        uint32_t quick = calls;
        /* Song data and the volume header say nothing. */
        computer(&w, MAC_VOLUME, 1);
        computer(&w, MAC_VOLUME + MAC_CATALOG + 3, 400);
        calls = 0;
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME && calls == quick);
        computer(&w, MAC_VOLUME + MAC_CATALOG + 2, 1);
        calls = 0;
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME && calls > quick);
        items = after;
        computer(&w, MAC_VOLUME + MAC_CATALOG, 1);
        calls = 0;
        fail = points + 1;
        assert(check(&w, 1, 0, 1) != FOLDERS_SAME);
        last = calls < fail;
        fail = 0;
        assert(check(&w, 1, 0, 1) != FOLDERS_UNKNOWN && check(&w, 1, 0, 1) == FOLDERS_SAME);
    }
    mac = 0;
    return points;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(argv[1 + i], "rb");
        assert(f && !fseek(f, 0, SEEK_END));
        long bytes = ftell(f);
        rewind(f);
        volumes[i] = malloc((size_t)bytes);
        assert(volumes[i] && fread(volumes[i], 1, (size_t)bytes, f) == (size_t)bytes);
        fclose(f);
        blocks = (uint32_t)(bytes / BLOCK);
    }
    table[510] = inner[510] = 0x55;
    table[511] = inner[511] = 0xaa;
    put(table + 446 + 8, 2);
    put(table + 446 + 12, FIRMWARE - 2);
    put(inner + 446 + 8, 3);
    put(inner + 446 + 12, blocks);

    unsigned points = 0;
    for (nested = 0; nested <= 3; nested += 3) {
        struct folders_watch w = start();
        calls = 0;
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME);
        uint32_t quick = calls;
        write_new(&w);
        assert(check(&w, 1, 0, 1) == FOLDERS_CHANGED && !w.blocks.count);
        assert(check(&w, 1, 0, 1) == FOLDERS_SAME);
        /* Another import or a manual one looks at every folder. */
        assert(check(&w, 2, 0, 0) == FOLDERS_CHANGED && check(&w, 1, 1, 0) == FOLDERS_SAME);
        /* A restart loses the writes, not the tree. It is not saved again. */
        w = (struct folders_watch){0};
        saves = 0;
        calls = 0;
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME && calls > quick && w.stamp && !saves);
        assert(check(&w, 1, 0, 0) == FOLDERS_SAME);
        w = start();
        volume = volumes[1];
        w = (struct folders_watch){0};
        assert(check(&w, 1, 0, 0) == FOLDERS_CHANGED);
        /* An unknown command looks at every folder. */
        w = start();
        volume = volumes[1];
        folders_command(&w, (const uint8_t[31]){[15] = 0x42});
        assert(check(&w, 1, 0, 0) == FOLDERS_CHANGED);

        /* Each call fails once, before and after the change. */
        for (uint32_t at = 1, last = 0; !last; at++) {
            w = start();
            calls = 0;
            fail = at;
            check(&w, 1, 0, 1);
            last = calls < at;
            fail = 0;
            write_new(&w);
            assert(check(&w, 1, 0, 0) == FOLDERS_CHANGED);

            w = start();
            write_new(&w);
            calls = 0;
            fail = at;
            assert(check(&w, 1, 0, 1) != FOLDERS_SAME);
            last = last && calls < at;
            fail = 0;
            assert(check(&w, 1, 0, 1) != FOLDERS_UNKNOWN);
            assert(check(&w, 1, 0, 1) == FOLDERS_SAME);
            points++;
        }
        /* A damaged cache is rebuilt. */
        for (uint32_t i = 0; i < 300; i++) {
            w = start();
            cache.data[(uint32_t)rand() % cache.size] ^= 1u << rand() % 8;
            cache.size -= i % 3 ? 0 : (uint32_t)rand() % cache.size;
            write_new(&w);
            assert(check(&w, 1, 0, 1) == FOLDERS_CHANGED);
        }
    }
    points += mac_disk();
    free(cache.data);
    free(volumes[0]);
    free(volumes[1]);
    printf("Failures at %u points: no change was missed\n", points);
}
