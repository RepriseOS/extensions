// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_FAT_H
#define FOLDER_FAT_H
#include <stdint.h>

/* Reads the folders of a FAT32 volume from its sectors. Never writes. */
enum { FAT_SECTOR = 512, FAT_WINDOW = 32768, FAT_NAME = 766 };

struct fat_disk {
    void *handle;
    /* Reads sectors of 512 bytes, counted from the start of the volume. Nonzero on
     * error or cancellation. */
    int (*read)(void *handle, uint32_t sector, void *out, uint32_t count);
};

struct fat_volume {
    struct fat_disk disk;
    uint32_t fat, data, clusters, root; /* sectors, sectors, count, cluster */
    uint32_t sectors_per_cluster;
    uint32_t table_at; /* the sector of table, 0 for none */
    _Alignas(32) unsigned char table[4096];
    _Alignas(32) unsigned char window[FAT_WINDOW];
};

struct fat_entry {
    uint32_t cluster, size, modified; /* modified: local time as Unix seconds */
    uint8_t folder, hidden;
    uint8_t foreign;     /* a short name in an unknown code page, name is empty */
    char name[FAT_NAME]; /* UTF-8 */
};

enum fat_result { FAT_OK, FAT_DAMAGED, FAT_IO, FAT_STOPPED, FAT_UNSUPPORTED };

enum fat_result fat_open(struct fat_volume *, struct fat_disk);

struct fat_visitor {
    void *ctx;
    /* The entries of a folder apart from ".", ".." and the volume label. */
    int (*entry)(void *ctx, const struct fat_entry *);
    /* Sectors that own the folder: one of them changes whenever an entry
     * does. NULL when nobody asks. */
    int (*extent)(void *ctx, uint32_t sector, uint32_t count);
};

/* The visitor may not read the volume. Nonzero from it gives FAT_STOPPED.
 * Visits are provisional until FAT_OK. */
enum fat_result fat_list(struct fat_volume *, uint32_t cluster, const struct fat_visitor *);
#endif
