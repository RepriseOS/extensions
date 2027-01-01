// SPDX-License-Identifier: GPL-3.0-only
#include "folders.h"
#include "hfs.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

static const char tree_name[] = "folders.fst";

enum {
    BLOCK = 4096,
    BLOCK_SECTORS = BLOCK / FAT_SECTOR,
    LINE = 32, /* reads go straight into whole cache lines */
    FIRST_WORDS = 16384,
    MOST_WORDS = 1 << 20,
    SERIAL = 67, /* the volume's serial number in the boot sector */
};

/* The saved tree follows its header. The checksum covers both. */
enum { MAGIC, RULES, VOLUME, STAMP, WORDS, CHECK, SAVED_HEADER = 8 };

static const uint32_t FORMAT = 0x31545346; /* FST1 */

void folders_command(struct folders_watch *f, const uint8_t *cbw)
{
    uint32_t first, count;
    enum disk_command kind = disk_command(cbw, &first, &count);
    if (kind == DISK_WRITES) {
        writes_add(&f->blocks, first, count);
    } else if (kind == DISK_UNKNOWN) {
        f->unknown = 1;
    }
}

static int read_sectors(void *handle, uint32_t sector, void *out, uint32_t count)
{
    (void)handle;
    return rv_media_library_step_stop() || !Fat_ReadSectors(0, sector, out, count, 0);
}

static uint32_t check(const uint32_t *p, uint32_t words)
{
    uint32_t a = 1, b = 0;
    for (uint32_t i = 0; i < words; i++) {
        if (i != CHECK) {
            a += p[i];
            a = a << 7 | a >> 25;
            b += a;
        }
    }
    return a ^ b;
}

static uint32_t *load(rv_extension_handle owner, struct tree *t)
{
    struct rv_file *file;
    uint32_t bytes = 0, got = 0, *p = NULL;
    if ((rv_cache_open)(owner, tree_name, RV_FILE_READ, &file) != RV_OK) {
        return NULL;
    }
    if (rv_file_size(owner, file, &bytes) == RV_OK && bytes > SAVED_HEADER * 4 &&
        bytes <= (MOST_WORDS + SAVED_HEADER) * 4 && !(bytes & 3)) {
        p = rv_alloc(owner, bytes);
    }
    int ok = p && rv_file_read(owner, file, p, bytes, &got) == RV_OK && got == bytes;
    rv_file_close(owner, file);
    if (ok && p[MAGIC] == FORMAT && p[WORDS] == bytes / 4 - SAVED_HEADER && p[CHECK] == check(p, bytes / 4)) {
        t->words = p + SAVED_HEADER;
        t->used = t->capacity = p[WORDS];
        if (tree_valid(t)) {
            return p;
        }
    }
    if (p) {
        rv_free(owner, p);
    }
    return NULL;
}

static int partition(const unsigned char *table, int i, uint32_t *first, uint32_t *count)
{
    memcpy(first, table + 446 + 16 * i + 8, 4);
    memcpy(count, table + 446 + 16 * i + 12, 4);
    return *first && *count;
}

/* The mounted volume. */
struct disk {
    struct tree_reader reader;
    uint32_t id; /* another for another volume */
    uint32_t at; /* of a sector that tells where the volume starts */
    const unsigned char *sector;
    _Alignas(LINE) unsigned char boot[FAT_SECTOR];

    union {
        struct fat_volume fat;
        struct hfs_volume hfs;
    } as;
};

/* Nonzero when nothing here can read it. */
static int open_disk(struct disk *d)
{
    if (!hfs_open(&d->as.hfs)) {
        d->reader = hfs_reader(&d->as.hfs);
        d->id = hfs_id(&d->as.hfs);
        d->at = HFS_HEADER;
        d->sector = d->as.hfs.header;
        return 0;
    }
    if (!Fat_GetDrive(0) || read_sectors(NULL, 0, d->boot, 1) ||
        fat_open(&d->as.fat, (struct fat_disk){NULL, read_sectors}) != FAT_OK) {
        return 1;
    }
    d->reader = tree_volume(&d->as.fat);
    memcpy(&d->id, d->boot + SERIAL, 4);
    d->at = 0;
    d->sector = d->boot;
    return 0;
}

static struct disk *disk_in(void *memory)
{
    return (void *)(((uintptr_t)memory + LINE - 1) & ~(uintptr_t)(LINE - 1));
}

static uint32_t big(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* The block of the HFS+ volume in a partition map of a Mac at `map`. */
static int mac_volume(unsigned char *block, uint32_t map, uint32_t *start)
{
    for (uint32_t i = 1, count = 1; i <= count && i < 64; i++) {
        if (Disk_ReadBlocks(block, map + i, 1) || block[0] != 'P' || block[1] != 'M') {
            return 1;
        }
        count = big(block + 4);
        if (!memcmp(block + 48, "Apple_HFS", 9)) {
            *start = big(block + 8);
            return 0;
        }
    }
    return 1;
}

/* The computer sees the disk from the end of the firmware partition. Where the
 * volume starts in there, in blocks. Nonzero when that is not certain. */
static int volume_start(unsigned char *block, const struct disk *d, uint32_t *start)
{
    uint32_t first, count;
    *start = 0;
    if (Disk_ReadBlocks(block, 0, 1) || block[510] != 0x55 || block[511] != 0xaa ||
        !partition(block, 0, &first, &count)) {
        return 1;
    }
    uint32_t seen = first + count;
    if (Disk_ReadBlocks(block, seen, 1)) {
        return 1;
    }
    if (!memcmp(block + d->at, d->sector, FAT_SECTOR)) {
        return 0;
    }
    /* A second partition table. */
    int mac = block[0] == 'E' && block[1] == 'R' && block[2] == BLOCK >> 8 && !block[3];
    if (mac ? mac_volume(block, seen, start)
            : block[510] != 0x55 || block[511] != 0xaa || !partition(block, 0, start, &count)) {
        return 1;
    }
    return Disk_ReadBlocks(block, seen + *start, 1) || memcmp(block + d->at, d->sector, FAT_SECTOR);
}

struct scan {
    struct disk disk;
    struct writes sectors;
    _Alignas(LINE) unsigned char block[BLOCK];
};

static enum folders_state compare(rv_extension_handle owner, struct folders_watch *f, uint32_t rules, int all,
                                  struct folders *out, struct scan *s)
{
    if (open_disk(&s->disk)) {
        return FOLDERS_UNKNOWN;
    }
    struct tree old = {0};
    uint32_t *saved = load(owner, &old), stamp = saved ? saved[STAMP] : 0;
    if (saved && (saved[VOLUME] != s->disk.id || saved[RULES] != rules)) {
        rv_free(owner, saved);
        saved = NULL;
    }
    const struct writes *known = NULL;
    if (saved && !all && !f->unknown && stamp == f->stamp) {
        uint32_t start;
        if (!volume_start(s->block, &s->disk, &start)) {
            writes_within(&s->sectors, &f->blocks, start, BLOCK_SECTORS);
            known = &s->sectors;
        }
    }
    enum folders_state state = FOLDERS_UNKNOWN;
    if (known && tree_untouched(&old, known)) {
        state = FOLDERS_SAME;
    } else {
        /* The catalog of a Mac's volume does not say which folder changed. */
        known = s->disk.at ? NULL : known;
        uint32_t words = saved ? old.used + old.used / 4 + 2048 : FIRST_WORDS;
        enum tree_result result = TREE_FULL;
        for (; result == TREE_FULL && words <= MOST_WORDS; words *= 2) {
            out->memory = rv_alloc(owner, (words + SAVED_HEADER) * 4);
            if (!out->memory) {
                break;
            }
            out->volume = s->disk.id;
            out->tree = (struct tree){.words = out->memory + SAVED_HEADER, .capacity = words};
            result = tree_build(&out->tree, &s->disk.reader, saved ? &old : NULL, known);
            if (result != TREE_OK) {
                folders_free(owner, out);
            }
        }
        if (result == TREE_OK) {
            state = out->tree.changed || out->tree.unread ? FOLDERS_CHANGED : FOLDERS_SAME;
        }
    }
    int kept = state == FOLDERS_SAME &&
               (!out->memory || (out->tree.used == old.used &&
                                 !memcmp(out->tree.words, old.words, old.used * sizeof *old.words)));
    if (saved) {
        rv_free(owner, saved);
    }
    if (kept) {
        f->blocks.count = 0;
        f->unknown = 0;
        f->stamp = stamp;
    } else if (state == FOLDERS_SAME) {
        /* The same files, but the folders own other sectors now. */
        folders_commit(owner, f, rules, out, NULL);
    }
    if (state == FOLDERS_SAME && !all) {
        folders_free(owner, out);
    }
    return state;
}

enum folders_state folders_check(rv_extension_handle owner, struct folders_watch *f, uint32_t rules, int all,
                                 struct folders *out)
{
    memset(out, 0, sizeof *out);
#ifdef rv_cache_open
    /* rv.mk guards optional imports when targeting an older core. */
    if (!rv_cache_open || !rv_cache_delete) {
        return FOLDERS_UNKNOWN;
    }
#endif
    void *memory = rv_alloc(owner, sizeof(struct scan) + LINE);
    if (!memory) {
        return FOLDERS_UNKNOWN;
    }
    struct scan *s = (void *)disk_in(memory);
    enum folders_state state = compare(owner, f, rules, all, out, s);
    rv_free(owner, memory);
    return state;
}

static int with_library(rv_extension_handle owner, struct folders *f, const struct tree_reader *reader)
{
    struct folders now = {.tree = {.capacity = f->tree.used + 2048}};
    now.memory = rv_alloc(owner, (now.tree.capacity + SAVED_HEADER) * 4);
    if (!now.memory) {
        return 0;
    }
    now.tree.words = now.memory + SAVED_HEADER;
    now.volume = f->volume;
    if (tree_commit(&now.tree, reader, &f->tree) != TREE_OK) {
        folders_free(owner, &now);
        return 0;
    }
    folders_free(owner, f);
    *f = now;
    return 1;
}

void folders_commit(rv_extension_handle owner, struct folders_watch *f, uint32_t rules, struct folders *from,
                    const struct tree_reader *reader)
{
    struct rv_file *file;
    f->stamp = 0;
    (rv_cache_delete)(owner, tree_name);
    if (reader && !with_library(owner, from, reader)) {
        return;
    }
    uint32_t *p = from->memory, words = from->tree.used + SAVED_HEADER;
    if (!p) {
        return;
    }
    tree_settle(&from->tree);
    memset(p, 0, SAVED_HEADER * 4);
    p[MAGIC] = FORMAT;
    p[RULES] = rules;
    p[VOLUME] = from->volume;
    p[STAMP] = Clock_GetMicroseconds() | 1;
    p[WORDS] = from->tree.used;
    p[CHECK] = check(p, words);
    if ((rv_cache_open)(owner, tree_name, RV_FILE_WRITE, &file) != RV_OK) {
        return;
    }
    int ok = rv_file_write(owner, file, p, words * 4) == RV_OK;
    rv_file_close(owner, file);
    if (!ok) {
        (rv_cache_delete)(owner, tree_name);
        return;
    }
    f->blocks.count = 0;
    f->unknown = 0;
    f->stamp = p[STAMP];
}

void folders_free(rv_extension_handle owner, struct folders *from)
{
    if (from->memory) {
        rv_free(owner, from->memory);
    }
    from->memory = NULL;
}

void *folders_open(rv_extension_handle owner, struct tree_reader *reader)
{
    void *memory = rv_alloc(owner, sizeof(struct disk) + LINE);
    if (memory && open_disk(disk_in(memory))) {
        rv_free(owner, memory);
        return NULL;
    }
    if (memory) {
        *reader = disk_in(memory)->reader;
    }
    return memory;
}

void folders_close(rv_extension_handle owner, void *memory)
{
    if (memory) {
        rv_free(owner, memory);
    }
}
