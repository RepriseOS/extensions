/* SPDX-License-Identifier: GPL-3.0-only */

/* The masks of cover_tiles.c: a byte to a row of a tile of 8 by 8 pixels, the leftmost
 * pixel in bit 0, the upper four rows in the first word. */

        .syntax unified
        .arch   armv5te
        .arm
        .text

        /* void cover_mask_spans(const uint16_t *spans, int32_t x, uint32_t pixels[2])
         * The pixels between both ends of each row, for a tile at x. */
        .macro  span_row out
        ldr     r4, [r0], #4
        rsb     r5, r1, r4, lsr #16     /* the end */
        mov     r4, r4, lsl #16
        rsb     r4, r1, r4, lsr #16
        bic     r5, r5, r5, asr #31
        bic     r4, r4, r4, asr #31
        cmp     r5, #8
        movgt   r5, #8
        cmp     r4, #8
        movgt   r4, #8
        mov     r4, r3, lsl r4
        bic     r4, r4, r3, lsl r5
        mov     \out, \out, lsr #8
        orr     \out, \out, r4, lsl #24
        .endm

        .global cover_mask_spans
        .type   cover_mask_spans, %function
cover_mask_spans:
        push    {r4-r7}
        mvn     r3, #0
        mov     r6, #0
        mov     r7, #0
        .rept   4
        span_row r6
        .endr
        .rept   4
        span_row r7
        .endr
        stmia   r2, {r6, r7}
        pop     {r4-r7}
        bx      lr
        .size   cover_mask_spans, . - cover_mask_spans

        /* uint32_t cover_mask_visible(const uint32_t near[4], const struct layer *layers,
         *                             int count, uint32_t pixels[2])
         * Takes the pixels at or behind those of the layers out of `pixels`. Returns 0
         * where none is left. A layer has the depths of a row, two in a word, and its
         * pixels. */
upper   .req r4
lower   .req r5
first   .req r6         /* the depths at both ends of the row */
last    .req r7

        .global cover_mask_visible
        .type   cover_mask_visible, %function
cover_mask_visible:
        push    {r4-r11, lr}
        ldmia   r3, {upper, lower}
        ldrh    first, [r0]
        ldrh    last, [r0, #14]
1:      subs    r2, r2, #1
        bmi     5f
        ldrh    r8, [r1]
        ldrh    r9, [r1, #14]
        /* Depths change evenly along a row, but for the rounding. */
        sub     r8, first, r8
        sub     r9, last, r9
        cmp     r8, #2
        cmpgt   r9, #2
        ble     2f
        ldr     r8, [r1, #16]
        ldr     r9, [r1, #20]
        add     r1, r1, #24
        bics    upper, upper, r8
        bic     lower, lower, r9
        bne     1b
        cmp     lower, #0
        bne     1b
        b       5f
2:      cmn     r8, #2
        cmnlt   r9, #2
        addlt   r1, r1, #24
        blt     1b

        /* The covers cross in the tile, or touch. r10: the pixels behind. */
        mov     r10, #0
        mov     r12, #0
3:      ldrh    r8, [r0, r12]
        ldrh    r9, [r1, r12]
        mov     r10, r10, lsr #1
        add     r12, r12, #2
        cmp     r8, r9
        orrhs   r10, r10, #0x80
        cmp     r12, #16
        blo     3b
        orr     r10, r10, r10, lsl #8
        orr     r10, r10, r10, lsl #16
        ldr     r8, [r1, #16]
        ldr     r9, [r1, #20]
        add     r1, r1, #24
        and     r8, r8, r10
        and     r9, r9, r10
        bic     upper, upper, r8
        bic     lower, lower, r9
        b       1b

5:      stmia   r3, {upper, lower}
        orr     r0, upper, lower
        pop     {r4-r11, pc}
        .size   cover_mask_visible, . - cover_mask_visible
        .section .note.GNU-stack, "", %progbits
