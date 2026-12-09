/* SPDX-License-Identifier: GPL-3.0-only */

/* What libwavpack takes from Rockbox's codec headers, for a build outside
 * Rockbox. Its config.h includes this file. No IRAM: the decoder runs from
 * the extension's image. */
#ifndef WAVPACK_CODECLIB_H
#define WAVPACK_CODECLIB_H

#if defined(__arm__)
#define CPU_ARM 1
#define CPU_ARM_CLASSIC 1
#endif

#ifdef __ASSEMBLER__
/* Rockbox's return macros from firmware/export/config.h.
 * Rockbox is GPL-2.0-or-later; this version is GPL-3.0-only.
 * On ARMv5 a load into pc returns to Thumb callers too. */
.macro ldmpc cond="", order="ia", regs
    ldm\order\cond sp!, { \regs, pc }
.endm
.macro ldrpc cond=""
    ldr\cond pc, [sp], #4
.endm
#else
#include <stddef.h>
#include <stdint.h>
#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define letoh32(x) (x) /* the iPod is little-endian */
#define letoh16(x) (x)
#define htole32(x) (x)
#define htole16(x) (x)
void *memcpy(void *to, const void *from, size_t bytes);
void *memset(void *to, int value, size_t bytes);
int memcmp(const void *a, const void *b, size_t bytes);
#endif

#endif
