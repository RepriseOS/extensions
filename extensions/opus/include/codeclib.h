/* SPDX-License-Identifier: GPL-3.0-only */

/* What libopus takes from Rockbox's codeclib.h: the C library and the
 * allocator its config.h names for opus_alloc. The extension supplies
 * _ogg_malloc and _ogg_free. */
#ifndef OPUS_CODECLIB_H
#define OPUS_CODECLIB_H
#include <stddef.h>
#include <stdint.h>
void *memcpy(void *to, const void *from, size_t bytes);
void *memmove(void *to, const void *from, size_t bytes);
void *memset(void *to, int value, size_t bytes);
int memcmp(const void *a, const void *b, size_t bytes);
void *_ogg_malloc(size_t bytes);
void _ogg_free(void *block);
#endif
