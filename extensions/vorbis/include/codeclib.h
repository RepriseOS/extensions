/* SPDX-License-Identifier: GPL-3.0-only */

/* What Tremor and Rockbox's MDCT take from Rockbox's codec headers, for a
 * build outside Rockbox. Its codecs.h and codecs/lib/codeclib.h include this
 * file. No IRAM: the decoder runs from the extension's image. */
#ifndef VORBIS_CODECLIB_H
#define VORBIS_CODECLIB_H
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#if defined(__arm__) && !defined(__thumb__) /* the inline assembly is ARM */
#define CPU_ARM 1
#define ARM_ARCH 5
#endif

#define ROCKBOX_LITTLE_ENDIAN 1
#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define NO_INLINE __attribute__((noinline))
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define alloca(bytes) __builtin_alloca(bytes)
#define letoh32(x) (x) /* the iPod is little-endian */
#define MEM_ALIGN_ATTR __attribute__((aligned(16)))
/* Tremor's tables in Rockbox's codec lib carry these. */
#define ICODE_ATTR_TREMOR_MDCT
#define ICONST_ATTR_TREMOR_WINDOW

void *memcpy(void *to, const void *from, size_t bytes);
void *memmove(void *to, const void *from, size_t bytes);
void *memset(void *to, int value, size_t bytes);
int memcmp(const void *a, const void *b, size_t bytes);

#include "mdct.h"
#endif
