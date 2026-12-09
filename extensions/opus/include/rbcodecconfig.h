/* SPDX-License-Identifier: GPL-3.0-only */

/* What libopus's config.h and ARM kernels take from Rockbox's configuration,
 * for a build outside Rockbox. Assembly includes it too. */
#ifndef OPUS_RBCODECCONFIG_H
#define OPUS_RBCODECCONFIG_H

/* config.h compares CONFIG_CPU with Rockbox's PortalPlayer ids and
 * ARCH_PROFILE with its Cortex-M profile; neither matches here. */
#define PP5022 1
#define PP5024 2
#define S5L8702 3
#define CONFIG_CPU S5L8702
#define ARM_PROFILE_CLASSIC 1
#define ARM_PROFILE_MICRO 2
#define ARCH_PROFILE ARM_PROFILE_CLASSIC

#if defined(__arm__)
#define CPU_ARM 1
#define ARM_ARCH 5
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
#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define MEM_ALIGN_ATTR __attribute__((aligned(16)))
#endif

#endif
