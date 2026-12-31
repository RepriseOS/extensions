/* SPDX-License-Identifier: GPL-3.0-only */

/* void cover_loop_nearest(struct cover_run *run)
 * void cover_loop_nearest_low(struct cover_run *run)
 * void cover_loop_soft(struct cover_run *run)
 * void cover_loop_wide(struct cover_run *run)
 *
 * Draw a tile of 8 by 8 pixels of an upright picture with 128 texels to a row.
 * The columns of texels are the same in each row, so `run` has the first texel
 * of each. A soft pixel is the average of two texels, a wide one of four. The
 * picture has 128 rows, for
 * cover_loop_nearest_low 64. The places of all covered rows have to lie inside it.
 *
 * Two pixels are worked out together. Their places in t have 16 bits and share a
 * word. */

        .syntax unified
        .arch   armv5te
        .arm
        .text

columns .req r0         /* the texels at the upper end, by pixel */
t       .req r1         /* of two pixels */
step    .req r2
down    .req r3         /* from the upper to the lower texels, for two pixels */
ROW     .req r4         /* the bits of a row in the offset of a texel */
HALVES  .req r5         /* pixels without the lowest bit of each channel */
lift    .req r5         /* what two pixels get added */
to      .req r6
p       .req r7
q       .req r8
u       .req r9
v       .req r10
upper   .req r11        /* the offsets of a row */
lower   .req r12
kept    .req lr

        /* struct cover_run */
        .equ    RUN_COVERAGE, 28
        .equ    RUN_LIFT, 36
        .equ    STRIDE, 640

        /* The stack. */
        .equ    RUN, 0
        .equ    ROWS, 4
        .equ    MASK, 8
        .equ    LEFT, 12
        .equ    WIDE, 16
        .equ    DOWN_LEFT, 20
        .equ    DOWN_WIDE, 24
        .equ    LAST, 28
        .equ    FRAME, 32

        /* p: the average of p and q, rounded down. */
        .macro  average out
        eor     upper, p, q
        and     upper, upper, HALVES
        and     p, p, q
        add     \out, p, upper, lsr #1
        .endm

        /* out: two pixels. */
        .macro  two_nearest shift, out
        and     upper, ROW, t, lsr #\shift
        ldmia   columns!, {p, q}
        and     lower, ROW, t, lsr #(16 + \shift)
        add     t, t, step
        ldrh    q, [q, lower]
        ldrh    p, [p, upper]
        add     upper, lift, q, lsl #16
        add     \out, upper, p
        .endm

        .macro  two_soft shift, out
        ldmia   columns!, {p, q, u, v}
        and     upper, ROW, t, lsr #\shift
        add     lower, t, down
        and     kept, ROW, lower, lsr #\shift
        ldrh    p, [p, upper]
        and     upper, ROW, t, lsr #(16 + \shift)
        and     lower, ROW, lower, lsr #(16 + \shift)
        ldrh    u, [u, upper]
        ldrh    v, [v, lower]
        ldrh    q, [q, kept]
        add     t, t, step
        orr     p, p, u, lsl #16
        orr     q, q, v, lsl #16
        average \out
        .endm

        /* out: the averages of both pairs of texels of a pixel. */
        .macro  pairs shift, out
        ldmia   columns!, {p, q, u, v}
        add     lower, t, down
        and     upper, ROW, t, lsr #\shift
        and     lower, ROW, lower, lsr #\shift
        ldrh    u, [u, upper]
        ldrh    v, [v, lower]
        ldrh    p, [p, upper]
        ldrh    q, [q, lower]
        orr     p, p, u, lsl #16
        orr     q, q, v, lsl #16
        average \out
        .endm

        .macro  two_wide shift, out
        pairs   \shift, kept
        pairs   (16 + \shift), p
        add     t, t, step
        /* The first pairs of both pixels go to one word, the second ones to
         * another. */
        eor     u, kept, p, lsl #16
        mov     u, u, lsr #16
        eor     p, p, u
        eor     q, kept, u, lsl #16
        eor     upper, p, q
        and     upper, upper, HALVES
        orr     p, p, q
        sub     \out, p, upper, lsr #1
        .endm

        .macro  loop name, two, shift, step_columns, soft
        .global \name
        .type   \name, %function
\name:  push    {r4-r11, lr}
        sub     sp, sp, #FRAME
        mov     r12, #0
        stmia   sp, {r0, r12}
        mov     ROW, #(0xff00 >> \shift & 0xff00)
        .if     \soft
        ldr     down, [r0, #24]
        ldr     HALVES, =0xf7def7de
        .endif
        ldr     r1, [r0, #RUN_COVERAGE]
        ldr     r2, [r0, #(RUN_COVERAGE + 4)]
        and     r1, r1, r2
        cmn     r1, #1
        beq     whole_\name
1:      ldmia   sp, {r12, lr}           /* the run, the row */
        add     r7, r12, lr
        ldrb    r2, [r7, #RUN_COVERAGE]
        .if     \soft == 0
        add     r7, r12, lr, lsl #2
        ldr     lift, [r7, #RUN_LIFT]
        .endif
        ldmia   r12, {r0, r6, r8-r11}   /* t at both sides, with their steps */
        add     r7, r6, #STRIDE
        add     r9, r9, r8
        add     r11, r11, r10
        str     r7, [r12, #4]
        str     r9, [r12, #8]
        str     r11, [r12, #16]
        cmp     r2, #0xff
        bne     3f
2:      sub     r10, r10, r8
        mov     r10, r10, asr #3
        add     t, r8, r8, lsl #16
        add     t, t, r10, lsl #16
        add     step, r10, r10, lsl #16
        mov     step, step, lsl #1
        .rept   4
        \two    \shift, p
        str     p, [to], #4
        .endr
        ldr     lr, [sp, #ROWS]
        add     lr, lr, #1
        str     lr, [sp, #ROWS]
        cmp     lr, #8
        bne     1b
        add     sp, sp, #FRAME
        pop     {r4-r11, pc}

3:      cmp     r2, #0
        beq     5f
        str     r2, [sp, #MASK]
        sub     r10, r10, r8
        mov     r10, r10, asr #3
        add     t, r8, r8, lsl #16
        add     t, t, r10, lsl #16
        add     step, r10, r10, lsl #16
        mov     step, step, lsl #1
        .irp    n, 0, 1, 2, 3
        ldr     p, [sp, #MASK]
        tst     p, #(3 << (2 * \n))
        addeq   t, t, step
        addeq   columns, columns, #\step_columns
        beq     4f
        \two    \shift, p
        ldr     q, [sp, #MASK]
        tst     q, #(1 << (2 * \n))
        strhne  p, [to, #(4 * \n)]
        tst     q, #(2 << (2 * \n))
        movne   p, p, lsr #16
        strhne  p, [to, #(4 * \n + 2)]
4:
        .endr
5:      ldr     lr, [sp, #ROWS]
        add     lr, lr, #1
        str     lr, [sp, #ROWS]
        cmp     lr, #8
        bne     1b
        add     sp, sp, #FRAME
        pop     {r4-r11, pc}

        /* All pixels. The places go from row to row with the values at the left side
         * and the way to the right side. */
whole_\name:
        ldmia   r0, {r0, r6, r8-r11}
        sub     r10, r10, r8
        sub     r11, r11, r9
        str     r9, [sp, #DOWN_LEFT]
        str     r11, [sp, #DOWN_WIDE]
        add     lr, to, #(8 * STRIDE)
        str     lr, [sp, #LAST]
        b       7f
6:      ldr     r8, [sp, #LEFT]
        ldr     r9, [sp, #DOWN_LEFT]
        ldr     r10, [sp, #WIDE]
        ldr     r11, [sp, #DOWN_WIDE]
        add     r8, r8, r9
        add     r10, r10, r11
        sub     columns, columns, #(4 * \step_columns)
        add     to, to, #(STRIDE - 16)
7:      str     r8, [sp, #LEFT]
        str     r10, [sp, #WIDE]
        mov     r10, r10, asr #3
        add     t, r8, r8, lsl #16
        add     t, t, r10, lsl #16
        add     step, r10, r10, lsl #16
        mov     step, step, lsl #1
        .if     \soft == 0
        ldr     r7, [sp, #RUN]
        ldr     lift, [r7, #RUN_LIFT]
        add     r7, r7, #4
        str     r7, [sp, #RUN]
        .endif
        .rept   4
        \two    \shift, p
        str     p, [to], #4
        .endr
        ldr     r7, [sp, #LAST]
        add     r8, to, #(STRIDE - 16)
        cmp     r8, r7
        blo     6b
        add     sp, sp, #FRAME
        pop     {r4-r11, pc}
        .ltorg
        .size   \name, . - \name
        .endm

        loop    cover_loop_nearest, two_nearest, 1, 8, 0
        loop    cover_loop_nearest_low, two_nearest, 2, 8, 0
        loop    cover_loop_soft, two_soft, 1, 16, 1
        loop    cover_loop_wide, two_wide, 1, 32, 1
        .section .note.GNU-stack, "", %progbits
