/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* int Array_GetAt(void *array, int index, void *out) for an array of 4-byte
 * elements with Apple's plain copy method: 1 with the element in *out. The
 * size method returns 4 or the array's own size field. Any other array, and an
 * index outside it (0x7fffffff means the last element), goes on to Apple's code
 * past the word the fix patches. */
    .syntax unified
    .arch armv5te
    .arm
    .text
    .global array_get_at
    .type array_get_at, %function
array_get_at:
    ldr r3, [r0]
    ldr ip, .Lcopy_method
    ldr r3, [r3, #Array_copy_element_method]
    cmp r3, ip
    ldreq r3, [r0]
    ldreq ip, .Lsize_field_method
    ldreq r3, [r3, #Array_element_bytes_method]
    bne .Lapple
    cmp r3, ip
    ldreq r3, [r0, #Array_element_bytes]
    ldrne ip, .Lsize_4_method
    moveq ip, #4
    cmp r3, ip
    ldreq r3, [r0, #Array_count]
    bne .Lapple
    cmp r1, r3
    bhs .Lapple
    ldr r3, [r0, #Array_storage]
    mov r0, #1
    ldr r3, [r3, r1, lsl #2]
    str r3, [r2]
    bx lr
.Lapple:
    push {r4-r8, lr}
    ldr pc, .Lrest
.Lcopy_method:
    .word ADDR_Array_CopyElement
.Lsize_field_method:
    .word ADDR_Array_ElementBytesField
.Lsize_4_method:
    .word ADDR_Array_ElementBytes4
.Lrest:
    .word ADDR_Array_GetAt + 4
    .size array_get_at, . - array_get_at
