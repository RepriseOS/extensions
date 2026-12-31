#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Usage: check-arm.sh SDK arm-elf-eabi-gcc reprisevm/build/qemu-system-arm
set -eu
sdk=${1:?pass the RVX SDK directory}
cc=${2:?pass the ARM compiler}
qemu=${3:?pass RepriseVM qemu-system-arm}
dsp=$(dirname "$0")/..
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

compile() {
    "$cc" -mcpu=arm926ej-s -marm -Os -ffreestanding -fno-builtin \
        -I"$sdk" -I"$dsp" -c "$@"
}
compile -Ddsp_cascade_run=reference_run -Ddsp_cascade_rest=reference_rest \
    "$dsp/cascade.c" -o "$work/reference.o"
compile -Ddsp_limiter_run=reference_limiter_run \
    -Ddsp_fade_run_limited=reference_fade_run_limited \
    "$dsp/limiter.c" -o "$work/reference-limiter.o"
compile -DDSP_ARM_CASCADE "$dsp/cascade.c" -o "$work/cascade.o"
compile -DDSP_ARM_CASCADE "$dsp/limiter.c" -o "$work/limiter.o"
compile "$dsp/cascade_arm.S" -o "$work/channel.o"
# The SDK's memory functions call Apple's firmware. This test boots alone.
cat > "$work/memory.c" <<'C'
#include <stddef.h>

void *memcpy(void *out, const void *in, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++)
        ((unsigned char *)out)[i] = ((const unsigned char *)in)[i];
    return out;
}

void *memset(void *out, int value, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++)
        ((unsigned char *)out)[i] = (unsigned char)value;
    return out;
}

int memcmp(const void *left, const void *right, size_t bytes)
{
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < bytes; i++)
        if (a[i] != b[i])
            return a[i] - b[i];
    return 0;
}
C
compile -fno-tree-loop-distribute-patterns "$work/memory.c" -o "$work/memory.o"
compile "$dsp/tests/arm_cascade.c" -o "$work/test.o"

# RepriseVM SDRAM. Return main's status via semihosting SYS_EXIT_EXTENDED.
cat > "$work/start.S" <<'ASM'
.arm
.global _start
_start:
    ldr sp, =0x09ff0000
    bl main
    ldr r1, =0x20026
    push {r0}
    push {r1}
    mov r1, sp
    mov r0, #0x20
    svc 0x123456
ASM
compile "$work/start.S" -o "$work/start.o"
"$cc" -nostdlib -Wl,-Ttext=0x08400000,-e,_start "$work"/*.o -lgcc -o "$work/test.elf"
"$qemu" -M iPod-Classic -kernel "$work/test.elf" -display none -audio none \
    -serial null -monitor none -semihosting
