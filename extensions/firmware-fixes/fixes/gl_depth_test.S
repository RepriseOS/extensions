/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* Apple's software GL tests the depth of a tile of 8 by 8 pixels before it
 * draws it. A pixel is nearer when its depth is below the one in the buffer.
 * It then writes its depth and sets its bit in the coverage. The covers of
 * Cover Flow stand upright, so their depth is the same in each row of a tile.
 * These functions work out one row of depths and test a row of the buffer at
 * once. A tile whose depth changes from row to row, or lies outside 0 to
 * 0x7fff, goes to Apple's code.
 *
 * uint32_t gl_test_depth(tile, planes, coverage)
 * uint32_t gl_test_depth_spans(tile, planes, spans, coverage)
 *   tile:     +4 depth buffer, 8 uint16_t per row, rows of a tile adjoin
 *   planes:   +0x10 depth of the first pixel, its step per pixel, its step per
 *             row, all with 4 bits of fraction, +0xb0 x of the first pixel
 *   spans:    first and last x + 1 of each row, uint16_t
 *   coverage: a byte per row, bit 0 for the leftmost pixel
 *   returns the coverage of all rows together
 *
 * GLTile_TestDepth does not clear its bits between rows: a pixel that passes
 * is also covered in each row below it. */

        .syntax unified
        .arch   armv5te
        .arm
        .text

depth   .req r0
pass    .req r2         /* the bits of the row */
near_0  .req r4         /* the depths of a row, two in a word */
near_1  .req r5
near_2  .req r6
near_3  .req r7
HIGH    .req r8         /* 0x80008000 */
rows    .req r9
all     .req r10
out     .req r11

        .macro  pair out, first, step
        mov     \out, \first, lsr #4
        add     \first, \first, \step
        bic     r12, \first, #15
        orr     \out, \out, r12, lsl #12
        add     \first, \first, \step
        .endm

        /* r9: planes. Leaves with the flags of a comparison: lo for a tile
         * these functions take. */
        .macro  depths
        ldr     r1, [r9, #0x10]
        ldr     r4, [r9, #0x14]
        ldr     r12, [r9, #0x18]
        add     r3, r4, r1
        rsb     lr, r4, r4, lsl #3
        add     lr, lr, r1
        orr     r3, r3, r1
        orr     r3, r3, lr
        teq     r12, #0
        movne   r3, #0x80000
        cmp     r3, #0x80000
        .endm

        .macro  row_of_depths
        mov     lr, r4
        pair    near_0, r1, lr
        pair    near_1, r1, lr
        pair    near_2, r1, lr
        pair    near_3, r1, lr
        mov     HIGH, #0x80000000
        orr     HIGH, HIGH, #0x8000
        .endm

        .global gl_test_depth
        .type   gl_test_depth, %function
gl_test_depth:
        push    {r4-r12, lr}
        mov     r9, r1
        depths
        bhs     apple_test
        row_of_depths
        mov     out, r2
        ldr     depth, [r0, #GLTile_depth]
        mov     rows, #8
        mov     all, #0
row:    ldmia   depth, {r1, r2, r3, r12}
        and     r1, r1, r2
        and     r3, r3, r12
        and     r1, r1, r3
        cmn     r1, #1
        bne     1f
        stmia   depth, {near_0-near_3}
        mov     all, #0xff
        strb    all, [out], #1
        add     depth, depth, #16
        subs    rows, rows, #1
        bne     row
        mov     r0, all
        pop     {r4-r12, pc}
        /* All eight pixels are candidates. Compare and write each depth
         * together, while its old pair is in a register. The low halves
         * compare shifted left so the other pixel cannot affect the flags. */
        .macro  cover_pair near, old, index
        mov     lr, \near, lsl #16
        cmp     lr, \old, lsl #16
        strhlo  \near, [depth, #(4 * \index)]
        bichs   pass, pass, #(1 << (2 * \index))
        mov     lr, \near, lsr #16
        cmp     lr, \old, lsr #16
        strhlo  lr, [depth, #(4 * \index + 2)]
        bichs   pass, pass, #(2 << (2 * \index))
        .endm

1:      ldmia   depth, {r1, r3, r8, r12}
        mov     pass, #0xff
        cover_pair near_0, r1, 0
        cover_pair near_1, r3, 1
        cover_pair near_2, r8, 2
        cover_pair near_3, r12, 3
        orr     all, all, pass
        /* Upright covers often have the same overlap for several rows.
         * r1, r3, r8, r12 still hold the four words before the test.
         * Reuse the result only while all eight old depths match. */
        push    {r4-r7}
        ldmia   depth, {r4-r7}
repeat_row:
        strb    all, [out], #1
        add     depth, depth, #16
        subs    rows, rows, #1
        beq     end_repeat
        ldr     lr, [depth]
        teq     lr, r1
        ldreq   lr, [depth, #4]
        teqeq   lr, r3
        ldreq   lr, [depth, #8]
        teqeq   lr, r8
        ldreq   lr, [depth, #12]
        teqeq   lr, r12
        stmiaeq depth, {r4-r7}
        beq     repeat_row
        pop     {r4-r7}
        b       row
end_repeat:
        pop     {r4-r7}
        mov     r0, all
        pop     {r4-r12, pc}

apple_test:
        mov     r1, r9
        ldr     pc, =(ADDR_GLTile_TestDepth + 4)

        .global gl_test_depth_spans
        .type   gl_test_depth_spans, %function
gl_test_depth_spans:
        push    {r4-r12, lr}
        mov     r9, r1
        push    {r1, r3}
        depths
        pop     {r1, r3}
        bhs     apple_test_spans
        ldr     r12, [r1, #0xb0]
        push    {r2, r3, r12}
        ldr     r1, [r1, #0x10]
        row_of_depths
        pop     {r2, out, r12}
        ldr     depth, [r0, #GLTile_depth]
        mov     rows, #8
        mov     all, #0
        push    {r2, r12}
spans_row:
        ldmia   sp, {r1, r12}
        ldrh    r2, [r1], #2
        ldrh    r3, [r1], #2
        str     r1, [sp]
        subs    r2, r2, r12
        movmi   r2, #0
        rsb     r3, r3, r12             /* x - end */
        cmn     r3, #8
        mvnlt   r3, #7                  /* -8 */
        adds    r3, r3, #8              /* pixels right of the span */
        cmp     r2, #8
        cmplt   r3, #8
        movge   pass, #0
        bge     1f
        mov     r12, #0xff
        mov     r3, r12, lsr r3
        ands    pass, r3, r12, lsl r2
        beq     1f
        ldmia   depth, {r1, r3, r12, lr}
        and     r1, r1, r3
        and     r12, r12, lr
        and     r1, r1, r12
        cmn     r1, #1
        blne    test_row
        bne     1f
        cmp     pass, #0xff
        stmiaeq depth, {near_0-near_3}
        blne    write_row
1:      strb    pass, [out], #1
        orr     all, all, pass
        add     depth, depth, #16
        subs    rows, rows, #1
        bne     spans_row
        mov     r0, all
        add     sp, sp, #8
        pop     {r4-r12, pc}

apple_test_spans:
        ldr     pc, =(ADDR_GLTile_TestDepthSpans + 4)

        /* Takes the bits of the pixels that are not nearer out of `pass` and
         * writes the depth of the others. A set high bit after the subtraction
         * is a depth at or behind the old one. */
        .macro  test_two near, index
        ldr     r1, [depth, #(4 * \index)]
        orr     r3, \near, HIGH
        bic     r12, r1, HIGH
        sub     r3, r3, r12
        bics    r3, r3, r1
        bicmi   pass, pass, #(2 << (2 * \index))
        tst     r3, #0x8000
        bicne   pass, pass, #(1 << (2 * \index))
        .endm

        .macro  write_two near, index
        movs    r1, pass, lsl #(31 - 2 * \index)
        strhmi  \near, [depth, #(4 * \index)]
        movcs   r3, \near, lsr #16
        strhcs  r3, [depth, #(4 * \index + 2)]
        .endm

test_row:
        test_two near_0, 0
        test_two near_1, 1
        test_two near_2, 2
        test_two near_3, 3
        cmp     pass, #0
        beq     2f
        cmp     pass, #0xff
        stmiaeq depth, {near_0-near_3}
        beq     2f
write_row:
        write_two near_0, 0
        write_two near_1, 1
        write_two near_2, 2
        write_two near_3, 3
2:      teq     depth, #0               /* ne */
        bx      lr
        .ltorg
        .size   gl_test_depth_spans, . - gl_test_depth_spans
        .section .note.GNU-stack, "", %progbits
