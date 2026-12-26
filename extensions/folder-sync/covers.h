/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FOLDER_SYNC_COVERS_H_INCLUDED
#define FOLDER_SYNC_COVERS_H_INCLUDED

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct cover {
    const char *path; /* Volume path */
    uint32_t offset;
    uint32_t size;
    uint32_t id;
    uint32_t stamp; /* Change stamp */
    uint8_t *owner;
    struct cover *next;
    struct cover *folder;
};

struct ls_opts;
const char *restore_covers(const char *root, void *memory, size_t capacity, uint32_t last_id);
const char *write_covers(const struct ls_opts *options, struct cover *covers, void *memory, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_COVERS_H_INCLUDED */
