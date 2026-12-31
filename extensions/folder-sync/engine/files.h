// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_FILES_H
#define FOLDER_FILES_H
#include "install.h"

/* The files of the library on the iPod's disk. */
struct disk_file {
    void *handle;
    uint32_t at, size;
    int unsaved; /* the handle can hold back a sector */
};

enum opened { OPENED, OPEN_MISSING, OPEN_FAILED };
enum opened disk_open(struct disk_file *, const char *path);
/* Makes the file, or fails when there is one: old bytes would stay at its end. */
enum opened disk_create(struct disk_file *, const char *path);
void disk_close(struct disk_file *);
struct source disk_source(struct disk_file *);
struct file_out disk_out(struct disk_file *);

enum opened disk_there(const char *path);
/* Nonzero on error. The new path is in the same folder and names no file. */
int disk_rename(const char *from, const char *to);
int disk_delete(const char *path);
/* Makes the folder and those above it. It can be there already. */
int disk_folder(const char *path);

extern const char *const library_paths[LIBRARY_FILES];
struct library_folder disk_library(void);
/* Has the drive write what is in its own cache. */
void disk_settle(void);
#endif
