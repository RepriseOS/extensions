// SPDX-License-Identifier: GPL-3.0-only
#include "hfs.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"

enum {
    ROOT = 2,
    BLOCK_SIZE = 40, /* in the volume header */
    CREATED = 16,
    FINDER_ID = 104,
    CATALOG = 272, /* its blocks at +12, then 8 extents */
    PAST_END = 0x30,
    ENTRIES_MOST = 0x7ffe,
    INVISIBLE = 0x4000,
    MAC_TIME = 2082844800u,
};

/* A reference on the volume with its lock. */
struct access {
    uint32_t words[4];
};

static uint32_t big(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* The driver, or NULL for another file system. */
static char *enter(struct access *a)
{
    VolumeAccess_Init(a, FileVolume_Disk);
    char *driver = FileVolumeRef_GetFileSystem(a, 1);
    if (driver && RV_FIELD(driver, 0, uint32_t) == ADDR_HfsVolume_vtable &&
        RV_FIELD(driver, HfsVolume_mounted, uint8_t) &&
        RV_FIELD(driver, HfsVolume_catalog + HfsCatalog_signature, uint16_t) == Hfs_PlusSignature) {
        return driver;
    }
    VolumeAccess_Destroy(a);
    return NULL;
}

int hfs_open(struct hfs_volume *v)
{
    struct access a;
    if (!enter(&a)) {
        return 1;
    }
    int failed = FileVolume_ReadSectors((void *)(uintptr_t)a.words[1], HFS_HEADER / 512, 1, v->header, 0);
    VolumeAccess_Destroy(&a);
    return failed || v->header[0] != 'H' || (v->header[1] != '+' && v->header[1] != 'X') ||
           big(v->header + BLOCK_SIZE) < 512;
}

uint32_t hfs_id(const struct hfs_volume *v)
{
    return big(v->header + CREATED) ^ big(v->header + FINDER_ID) ^ big(v->header + FINDER_ID + 4);
}

static int catalog(const struct hfs_volume *v, const struct fat_visitor *to)
{
    const unsigned char *p = v->header + CATALOG;
    uint32_t sectors = big(v->header + BLOCK_SIZE) / 512, left = big(p + 12);
    for (int i = 0; i < 8 && left; i++) {
        uint32_t first = big(p + 16 + 8 * i), count = big(p + 20 + 8 * i);
        if (!count) {
            break;
        }
        left -= count < left ? count : left;
        if (to->extent(to->ctx, first * sectors, count * sectors)) {
            return 1;
        }
    }
    /* The rest of it can be anywhere. */
    return left && to->extent(to->ctx, 0, UINT32_MAX);
}

enum { UNKNOWN = -1, WRONG = -2 };

/* How many entries a folder has. */
static int entries(struct hfs_volume *v, void *driver, const struct tree *t, uint32_t at, uint32_t folder)
{
    if (folder == ROOT || !tree_path(t, at, v->path, sizeof v->path)) {
        return UNKNOWN;
    }
    for (char *p = v->path; *p; p++) {
        *p = *p == '/' ? '\\' : *p;
    }
    uint32_t words[NativePath_bytes / 4];
    struct NativePath *path = (struct NativePath *)words;
    _Alignas(4) unsigned char info[HfsCatalogInfo_bytes] = {0};
    NativePath_InitUtf8(path, v->path);
    int failed = HfsVolume_GetInfo(driver, (struct NativeString *)path, info);
    NativePath_Destroy(path);
    uint32_t id = RV_FIELD(info, HfsCatalogInfo_id, uint32_t);
    return failed || !(info[HfsCatalogInfo_attributes] & 0x10) || id != folder
               ? WRONG
               : RV_FIELD(info, HfsCatalogInfo_valence, uint16_t);
}

/* The entry as a FAT folder would have it. */
static void take(struct fat_entry *e, const unsigned char *record)
{
    const char *name = RV_FIELD(record, CatalogRecord_name, const char *);
    e->folder = RV_FIELD(record, CatalogRecord_kind, uint16_t) == 1;
    e->hidden = 0;
    e->cluster = RV_FIELD(record, CatalogRecord_id, uint32_t);
    e->size = e->folder ? 0 : RV_FIELD(record, CatalogRecord_data_length, uint32_t);
    e->modified = RV_FIELD(record, CatalogRecord_modify_date, uint32_t) - MAC_TIME;
    e->foreign = !e->folder && RV_FIELD(record, CatalogRecord_data_length_high, uint32_t);
    uint32_t n = 0;
    for (; name[n] && n + 1 < sizeof e->name; n++) {
        e->foreign |= name[n] == ':' || name[n] == '\\' || name[n] == '/';
        e->name[n] = name[n];
    }
    e->foreign |= !n || name[n];
    e->name[e->foreign ? 0 : n] = 0;
}

static enum fat_result list(void *handle, const struct tree *t, uint32_t at, uint32_t folder,
                            const struct fat_visitor *to)
{
    struct hfs_volume *v = handle;
    if (folder == ROOT && to->extent && catalog(v, to)) {
        return FAT_STOPPED;
    }
    struct access a;
    char *driver = enter(&a);
    if (!driver) {
        return FAT_IO;
    }
    int count = entries(v, driver, t, at, folder), seen = 0;
    enum fat_result result = count == WRONG ? FAT_IO : FAT_OK;
    while (result == FAT_OK) {
        uint32_t id; /* set only without a record, like kind */
        uint16_t kind;
        CatalogRecord_Init(v->record);
        int failed = seen > ENTRIES_MOST
                         ? 1
                         : Catalog_ReadFolderEntry(driver + HfsVolume_catalog, folder, (uint16_t)(seen + 1),
                                                   v->record, &id, &kind);
        int visible = !failed && !(RV_FIELD(v->record, CatalogRecord_finder_flags, uint16_t) & INVISIBLE);
        if (visible) {
            take(&v->entry, v->record);
        }
        CatalogRecord_Destroy(v->record);
        if (failed) {
            /* A read that fails can look like the end. */
            result = failed == PAST_END && (count == UNKNOWN || count == seen) ? FAT_OK : FAT_IO;
            break;
        }
        seen++;
        if ((visible && to->entry(to->ctx, &v->entry)) || rv_media_library_step_stop()) {
            result = FAT_STOPPED;
        }
    }
    VolumeAccess_Destroy(&a);
    return result;
}

struct tree_reader hfs_reader(struct hfs_volume *v)
{
    return (struct tree_reader){v, ROOT, list};
}
