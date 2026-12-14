/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include <stddef.h>

struct cover {
    const char *path;
    uint32_t offset, size, id, stamp;
    uint8_t *owner;
    struct cover *next;
};

struct ls_opts;
const char *write_covers(const struct ls_opts *options, struct cover *covers, void *memory, size_t capacity);
int ls_art_directory(const char *path);
