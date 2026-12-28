/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* The index of an uncompressed ZIP file, the format of an .eapp package.
 * It makes no firmware calls, so zip_test.c runs it on a computer. */

#include <stdint.h>

/* `read` copies exactly `bytes` bytes from `at`; 0 on failure. */
struct zip_file {
    int (*read)(void *ctx, uint32_t at, void *out, uint32_t bytes);
    void *ctx;
    uint32_t bytes;
};

/* The list of files at the end of a ZIP file. */
struct zip_directory {
    uint32_t at, bytes, count;
};

#define ZIP_DIRECTORY_MOST (256 * 1024)

/* One file. The records follow each other, zip_next steps through them. */
struct zip_entry {
    uint32_t hash; /* zip_hash of the name */
    uint32_t at;   /* of the header before its data */
    uint32_t bytes;
    char name[];
};

struct zip_index {
    uint32_t count, limit; /* `limit` is where the directory starts: data ends before it */
    struct zip_entry *first;
};

/* A name as FAT compares it: capitals count as small letters. */
uint32_t zip_hash(const char *name);
int zip_same_name(const char *a, const char *b);

/* Finds the list of files. 0 for another file or one with a comment. */
int zip_find_directory(const struct zip_file *file, struct zip_directory *directory);

/* Reads the list into `space`, `directory->bytes` bytes aligned to 4, which
 * then holds the records of `index`. NULL on success, otherwise the reason: a
 * package holds only stored files with different names. Folders and the files
 * macOS adds are left out. */
const char *zip_read_index(const struct zip_file *file, const struct zip_directory *directory,
                           void *space, struct zip_index *index);

const struct zip_entry *zip_next(const struct zip_entry *entry);
const struct zip_entry *zip_find(const struct zip_index *index, const char *name);
const struct zip_entry *zip_find_hash(const struct zip_index *index, uint32_t hash);

/* Where the data of `entry` starts; 0 when its header contradicts the list. */
uint32_t zip_data(const struct zip_file *file, const struct zip_index *index,
                  const struct zip_entry *entry);
