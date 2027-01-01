// SPDX-License-Identifier: GPL-3.0-only
#include "fat.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum {
    ENTRY = 32,
    TABLE_SECTORS = 4096 / FAT_SECTOR,
    ENTRIES_PER_SECTOR = FAT_SECTOR / 4,
    FOLDER_BYTES = 65536 * ENTRY, /* the limit of the format */
    LONG_SLOTS = 20,
    UNITS = 13,
    READ_ONLY_HIDDEN_SYSTEM_VOLUME = 0x0f,
    HIDDEN = 0x02,
    VOLUME = 0x08,
    FOLDER = 0x10,
};

static uint32_t half(const unsigned char *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t word(const unsigned char *p)
{
    return half(p) | half(p + 2) << 16;
}

enum fat_result fat_open(struct fat_volume *v, struct fat_disk disk)
{
    v->disk = disk;
    v->table_at = 0;
    unsigned char *b = v->window;
    if (disk.read(disk.handle, 0, b, 1)) {
        return FAT_IO;
    }
    if (b[510] != 0x55 || b[511] != 0xaa) {
        return FAT_UNSUPPORTED;
    }
    /* A volume may count in larger sectors. Here a sector always has 512 bytes. */
    uint32_t unit = half(b + 11) / FAT_SECTOR, cluster = b[13] * unit, tables = b[16];
    uint32_t reserved = half(b + 14) * unit, table = word(b + 36), sectors = word(b + 32);
    if (half(b + 11) % FAT_SECTOR || !unit || unit > 8 || (unit & (unit - 1)) || !cluster ||
        (cluster & (cluster - 1)) || !reserved || !tables || half(b + 17) || half(b + 22) || !table ||
        half(b + 42)) {
        return FAT_UNSUPPORTED;
    }
    if (tables > 2 || table > (UINT32_MAX - reserved) / tables / unit) {
        return FAT_DAMAGED;
    }
    table *= unit;
    v->fat = reserved;
    v->data = reserved + tables * table;
    if (sectors > UINT32_MAX / unit || sectors * unit <= v->data) {
        return FAT_DAMAGED;
    }
    sectors *= unit;
    v->sectors_per_cluster = cluster;
    v->clusters = (sectors - v->data) / cluster;
    v->root = word(b + 44);
    if (v->clusters >= 0x0ffffff5 ||
        (v->clusters + 2 + ENTRIES_PER_SECTOR - 1) / ENTRIES_PER_SECTOR > table || v->root < 2 ||
        v->root - 2 >= v->clusters) {
        return FAT_DAMAGED;
    }
    return FAT_OK;
}

static uint32_t table_sector(const struct fat_volume *v, uint32_t cluster)
{
    return v->fat + cluster / ENTRIES_PER_SECTOR;
}

/* The next cluster of a chain, 0 at its end. */
static enum fat_result follow(struct fat_volume *v, uint32_t cluster, uint32_t *next)
{
    uint32_t sector = table_sector(v, cluster);
    if (!v->table_at || sector < v->table_at || sector - v->table_at >= TABLE_SECTORS) {
        uint32_t left = v->data - sector;
        uint32_t count = left < TABLE_SECTORS ? left : TABLE_SECTORS;
        v->table_at = 0;
        if (v->disk.read(v->disk.handle, sector, v->table, count)) {
            return FAT_IO;
        }
        v->table_at = sector;
    }
    const unsigned char *p = v->table + (sector - v->table_at) * FAT_SECTOR;
    uint32_t value = word(p + cluster % ENTRIES_PER_SECTOR * 4) & 0x0fffffff;
    if (value >= 0x0ffffff8) {
        *next = 0;
        return FAT_OK;
    }
    if (value < 2 || value - 2 >= v->clusters) {
        return FAT_DAMAGED;
    }
    *next = value;
    return FAT_OK;
}

/* Up to `most` clusters that follow each other on disk, from `first`. */
static enum fat_result run(struct fat_volume *v, uint32_t first, uint32_t most, uint32_t *count,
                           uint32_t *next)
{
    *count = 1;
    for (;;) {
        enum fat_result result = follow(v, first + *count - 1, next);
        if (result != FAT_OK || *next != first + *count || *count >= most) {
            return result;
        }
        ++*count;
    }
}

static uint32_t cluster_sector(const struct fat_volume *v, uint32_t cluster)
{
    return v->data + (cluster - 2) * v->sectors_per_cluster;
}

static uint32_t most_clusters(const struct fat_volume *v)
{
    uint32_t bytes = v->sectors_per_cluster * FAT_SECTOR;
    return (FOLDER_BYTES + bytes - 1) / bytes;
}

static uint32_t unix_time(uint32_t date, uint32_t time)
{
    uint32_t year = 1980 + (date >> 9), month = date >> 5 & 15, day = date & 31;
    if (!month || month > 12 || !day) {
        return 0;
    }
    /* Days since 1970 of a calendar that starts its years in March. */
    uint32_t m = month > 2 ? month - 3 : month + 9, y = month > 2 ? year : year - 1;
    uint32_t days = y * 365 + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + day - 1 - 719468;
    return days * 86400 + (time >> 11) * 3600 + (time >> 5 & 63) * 60 + (time & 31) * 2;
}

struct long_name {
    uint16_t units[LONG_SLOTS * UNITS];
    uint32_t expected; /* the slot that comes next, 0 once the name is complete */
    uint32_t slots;    /* 0 for no name */
    uint8_t sum;
};

static void take_slot(struct long_name *n, const unsigned char *p)
{
    static const uint8_t at[UNITS] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    uint32_t order = p[0] & 0x3f;
    if (p[0] & 0x40) {
        n->slots = n->expected = order;
        n->sum = p[13];
    }
    if (!order || order > LONG_SLOTS || !n->slots || order != n->expected || p[13] != n->sum) {
        n->slots = 0;
        return;
    }
    n->expected--;
    for (unsigned i = 0; i < UNITS; i++) {
        n->units[(order - 1) * UNITS + i] = (uint16_t)half(p + at[i]);
    }
}

static int belongs(const struct long_name *n, const unsigned char *p)
{
    uint8_t sum = 0;
    for (unsigned i = 0; i < 11; i++) {
        sum = (uint8_t)((sum >> 1 | sum << 7) + p[i]);
    }
    return n->slots && !n->expected && sum == n->sum;
}

static uint32_t encode(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    uint32_t n = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (uint32_t i = n - 1; i; i--) {
        out[i] = (char)(0x80 | (cp & 63));
        cp >>= 6;
    }
    out[0] = (char)(cp | (n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0));
    return n;
}

/* 0 for a name that is empty, unpaired or holds a separator. */
static int long_text(const struct long_name *n, char *out)
{
    uint32_t used = 0, count = n->slots * UNITS;
    for (uint32_t i = 0; i < count && n->units[i]; i++) {
        uint32_t cp = n->units[i];
        if (i >= 255 || cp < 32 || cp == '/' || cp == '\\' || cp == ':') {
            return 0;
        }
        if (cp >= 0xd800 && cp < 0xe000) {
            uint32_t low = i + 1 < count ? n->units[i + 1] : 0;
            if (cp >= 0xdc00 || low < 0xdc00 || low >= 0xe000) {
                return 0;
            }
            cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
            i++;
        }
        used += encode(out + used, cp);
    }
    out[used] = 0;
    return used != 0;
}

static int short_text(const unsigned char *p, char *out)
{
    uint32_t used = 0;
    for (unsigned part = 0; part < 2; part++) {
        unsigned from = part ? 8 : 0, to = part ? 11 : 8;
        while (to > from && p[to - 1] == ' ') {
            to--;
        }
        if (part && to > from) {
            out[used++] = '.';
        }
        for (unsigned i = from; i < to; i++) {
            unsigned c = p[i];
            if (c <= 32 || c >= 127 || c == '/' || c == '\\' || c == ':') {
                return 0;
            }
            /* Windows keeps the case of a name without a long one in byte 12. */
            if (c >= 'A' && c <= 'Z' && p[12] & (part ? 0x10 : 0x08)) {
                c += 'a' - 'A';
            }
            out[used++] = (char)c;
        }
    }
    out[used] = 0;
    return used && out[0] != '.';
}

struct listing {
    struct long_name name;
    struct fat_entry entry;
    const struct fat_visitor *visitor;
};

/* -1 at the end of the folder. */
static int take(const struct fat_volume *v, struct listing *l, const unsigned char *p)
{
    if (!p[0]) {
        return -1;
    }
    if (p[0] == 0xe5) {
        l->name.slots = 0;
        return FAT_OK;
    }
    if ((p[11] & 0x3f) == READ_ONLY_HIDDEN_SYSTEM_VOLUME) {
        take_slot(&l->name, p);
        return FAT_OK;
    }
    int named = belongs(&l->name, p);
    if (p[11] & VOLUME || (p[0] == '.' && (p[1] == ' ' || (p[1] == '.' && p[2] == ' ')))) {
        l->name.slots = 0;
        return FAT_OK;
    }
    struct fat_entry *e = &l->entry;
    e->cluster = half(p + 26) | (half(p + 20) & 0x0fff) << 16;
    e->size = word(p + 28);
    e->modified = unix_time(half(p + 24), half(p + 22));
    e->folder = (p[11] & FOLDER) != 0;
    e->hidden = (p[11] & HIDDEN) != 0;
    e->foreign = !(named && long_text(&l->name, e->name)) && !short_text(p, e->name);
    if (e->foreign) {
        e->name[0] = 0;
    }
    l->name.slots = 0;
    if (e->folder && (e->cluster < 2 || e->cluster - 2 >= v->clusters)) {
        return FAT_DAMAGED;
    }
    return l->visitor->entry(l->visitor->ctx, e) ? FAT_STOPPED : FAT_OK;
}

static int own(const struct listing *l, uint32_t sector, uint32_t count)
{
    return l->visitor->extent && l->visitor->extent(l->visitor->ctx, sector, count);
}

enum fat_result fat_list(struct fat_volume *v, uint32_t cluster, const struct fat_visitor *visitor)
{
    struct listing l;
    l.name.slots = 0;
    l.visitor = visitor;
    uint32_t left = most_clusters(v), window = FAT_WINDOW / FAT_SECTOR, count = 1;
    if (cluster < 2 || cluster - 2 >= v->clusters) {
        return FAT_DAMAGED;
    }
    for (;;) {
        uint32_t sector = cluster_sector(v, cluster), end = sector + count * v->sectors_per_cluster;
        if (own(&l, sector, end - sector)) {
            return FAT_STOPPED;
        }
        while (sector < end) {
            uint32_t n = end - sector < window ? end - sector : window;
            if (v->disk.read(v->disk.handle, sector, v->window, n)) {
                return FAT_IO;
            }
            for (uint32_t at = 0; at < n * FAT_SECTOR; at += ENTRY) {
                int status = take(v, &l, v->window + at);
                /* The next entry goes over the end mark, in a sector the
                 * folder owns. Its clusters after this one hold none. */
                if (status) {
                    return status < 0 ? FAT_OK : (enum fat_result)status;
                }
            }
            sector += n;
        }
        /* A full last cluster: the next entry changes the table. */
        uint32_t last = cluster + count - 1;
        left -= count;
        enum fat_result result = follow(v, last, &cluster);
        if (result != FAT_OK || !cluster) {
            return result == FAT_OK && own(&l, table_sector(v, last), 1) ? FAT_STOPPED : result;
        }
        if (!left) {
            return FAT_DAMAGED;
        }
        uint32_t next;
        result = run(v, cluster, left, &count, &next);
        if (result != FAT_OK) {
            return result;
        }
    }
}
