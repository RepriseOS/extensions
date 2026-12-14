/* SPDX-License-Identifier: GPL-3.0-only */
.syntax unified
.arm
.text
.align 2
.global wv_split_stereo
.type wv_split_stereo, %function
/* r0 holds interleaved pairs and becomes the left plane. r1 is the right
 * plane, r2 the number of frames. Load each group before overwriting it. */
wv_split_stereo:
    push    {r4-r11}
    mov     r3, r0
    cmp     r2, #4
    blo     2f
1:
    ldmia   r0!, {r4-r11}
    stmia   r3!, {r4,r6,r8,r10}
    stmia   r1!, {r5,r7,r9,r11}
    sub     r2, r2, #4
    cmp     r2, #4
    bhs     1b
2:
    cmp     r2, #0
    beq     4f
3:
    ldmia   r0!, {r4,r5}
    str     r4, [r3], #4
    str     r5, [r1], #4
    subs    r2, r2, #1
    bne     3b
4:
    pop     {r4-r11}
    bx      lr
.size wv_split_stereo, .-wv_split_stereo
