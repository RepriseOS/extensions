/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* .eapp packages, eApps in one file each at the top of a content folder. An
 * .eapp is an uncompressed ZIP, and every file is read where it lies in it:
 * Homebrew gives Apple a short alias as the file's path and the handlers here
 * open the package at the file's place when Apple opens the alias. */

#include <stdint.h>

#include "osos-2.0.5.h"
#include "rv_api.h"

#define PACKAGE_ID_BYTES 64

struct packages; /* of one scan, made with rv_alloc; NULL without any */

void packages_init(rv_extension_handle self);
/* Frees what the last started package left. */
void packages_unload(void);

/* rv_file_list of the folder `content` of the manifest. */
void content_list(rv_extension_handle self, const char *content,
                  int (*each)(const char *entry, int is_folder, void *arg), void *arg);

/* Reads the packages of `content`, a content folder, by file name, and adds
 * them to Apple's `list`; NULL only reads them. Of files with one id the
 * first counts. A folder of that id with a manifest counts before the file. */
struct packages *packages_scan(void *list, const char *content);
unsigned packages_count(const struct packages *packages);
int packages_has(const struct packages *packages, const char *id);
/* 1 when the folder `name` belongs to a package, whatever its case. */
int packages_own_folder(const struct packages *packages, const char *name);

/* 1 while packages_scan asks Apple about the package `id`. */
int package_is_scanned(const char *id);

/* 1 and the alias of `leaf` in `path` when the started package `id` has that
 * file. */
#define PACKAGE_ALIAS_BYTES 32
int package_alias(const char *id, const char *leaf, char path[PACKAGE_ALIAS_BYTES]);

/* As GameManifest_ReadWithOptionalSignature, for `id`: while it is scanned
 * and when it starts. */
int packages_read_manifest(const struct packages *packages, const char *id, void *out_manifest);
/* 1 when the package that started last is one of `packages`. */
int packages_have_started(const struct packages *packages);
/* Reads the program of the started package; 0 on failure. */
int packages_read_program(const char *id, void *buffer, uint32_t capacity, uint32_t *out_bytes);

/* Moves `offset`, a place in an icon file, to its place in the package at
 * `path`. 0 for a package without `bytes` bytes of icon there and for one that
 * is not listed. The icon of any other path stays where it is. */
int packages_icon(const struct packages *packages, const char *path, uint32_t *offset,
                  uint32_t bytes);

/* Filters at the calls of Apple's file worker and of its player's files. */
uint32_t on_game_file_open(void *handle, const char *path, int read_only, int volume,
                           const void *next, uint32_t buffer_bytes, int flag);
uint32_t on_media_file_open(void *handle, const char *path, int read_only, int volume,
                            const void *next, uint32_t buffer_bytes, int flag);
uint32_t on_file_seek(void *handle, uint32_t unused, uint32_t low, uint32_t high,
                      const void *next, uint32_t whence);
uint32_t on_file_size(void *handle, uint32_t *out, const void *next);
uint32_t on_file_position(void *handle, uint32_t *out, const void *next);
uint32_t on_file_stat(void *path, void *stat, uint16_t *out, const void *next);
uint32_t on_folder_list(void *list, void *queued, const void *next);
