// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_HFS_H
#define FOLDER_HFS_H
#include "tree.h"

/* The folders of an iPod that a Mac formatted, through the HFS+ driver of the
 * firmware. A folder's number in the catalog stands for its cluster. */
struct hfs_volume {
    _Alignas(32) unsigned char header[512]; /* the sector at HFS_HEADER */
    _Alignas(8) unsigned char record[0x238];
    struct fat_entry entry;
    char path[1024];
};

enum { HFS_HEADER = 1024 };

/* Nonzero when the mounted disk is no HFS+ volume or cannot be read. */
int hfs_open(struct hfs_volume *);
/* Another for another volume. */
uint32_t hfs_id(const struct hfs_volume *);
/* The root folder owns the catalog: it changes with every entry. */
struct tree_reader hfs_reader(struct hfs_volume *);
#endif
