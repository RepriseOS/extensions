/* SPDX-License-Identifier: GPL-3.0-only */

/* What the Rockbox ALAC decoder takes from Rockbox's codec headers, for a
 * build outside Rockbox. Its config.h includes this file. No IRAM: the
 * decoder runs from the extension's image. bs_generic follows Rockbox's
 * lib/rbcodec/codecs/lib/codeclib.h (GPL-2.0-or-later) for a CPU with CLZ;
 * this version is GPL-3.0-only. */

#ifndef ALAC_CODECLIB_H
#define ALAC_CODECLIB_H

/* Every build takes the decoder's CLZ paths, which CPU_ARM with ARM_ARCH 5
 * selects: on the host, __builtin_clz does what ARM's CLZ does, so the host
 * tests run the bit reader the iPod runs. Only an ARM build takes the
 * predictor in arm.S (CPU_ARM_CLASSIC); the host takes its C twin. */
#define CPU_ARM 1
#define ARM_ARCH 5
#if defined(__arm__)
#define CPU_ARM_CLASSIC 1
#define ARCH_ARM 1
#endif

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

#define BS_LOG2 0  /* floor(log2(v)) */
#define BS_CLZ 1   /* count leading zeros */
#define BS_SHORT 2 /* v fits in 16 bits */
#define BS_0_0 4   /* 0 maps to 0 */

/* As ARM's CLZ: 32 for 0, which __builtin_clz leaves undefined. */
static inline unsigned int bs_generic(unsigned int v, int mode)
{
    unsigned int r = v ? (unsigned int)__builtin_clz(v) : 32;
    if (mode & BS_CLZ) {
        if (mode & BS_0_0)
            r &= 31;
    } else {
        r = 31 - r;
        if (mode & BS_0_0 && (int)r < 0)
            r += 1;
    }
    return r;
}
#endif

#endif
