/* SPDX-License-Identifier: GPL-3.0-only */

/* void gl_soft_loop(tile, varyings, coverage)
 *
 * Takes the arguments of gl_nearest_loop in gl_texture_loops.S. Each pixel is
 * the average of two texels on a diagonal. They lie half a texel apart, or half
 * a pixel apart across where the picture is squeezed more than that, up to 16
 * texels. Pictures that are not 128 texels wide go to gl_nearest_loop. */

#include "osos-2.0.5.h"

        .syntax unified
        .arch   armv5te
        .arm
        .text

place   .req r0         /* of the first texel: t in the upper half, s in the lower */
to      .req r1
step    .req r2
apart   .req r3         /* from the first texel to the second */
shift   .req r4         /* 32 - log2 of the height, the coverage from bit 8.
                         * A shift takes the low byte. */
texels  .req r5
COLUMNS .req r6         /* 0xfe */
HALVES  .req r7         /* a pixel without the lowest bit of each channel */
a       .req r8
other   .req r9
u       .req r10
tile    .req r11
edges   .req r12
bytes   .req lr         /* the coverage bytes */

        .equ    ROWS, 0
        .equ    STRIDE, 4
        .equ    SHIFT, 8
        .equ    DOWN, 12                /* half a texel down */
        .equ    LAST_S, 16
        .equ    LAST_T, 20
        .equ    SAVED, 24
        .equ    S_STEP, 36
        .equ    WIDE_DOWN, 40
        .equ    FRAME, 44

        .equ    HALF_TEXEL, 0x100
        .equ    WIDEST, 0x2000

        /* a: the pixel at position. */
        .macro  sample position
        mov     a, \position, lsr shift
        and     u, COLUMNS, \position, lsr #8
        orr     a, u, a, lsl #8
        add     other, \position, apart
        ldrh    a, [texels, a]
        and     u, COLUMNS, other, lsr #8
        mov     other, other, lsr shift
        orr     other, u, other, lsl #8
        ldrh    other, [texels, other]
        eor     u, a, other
        and     u, u, HALVES
        and     a, a, other
        add     a, a, u, lsr #1
        .endm

        /* apart and a from the values of s at both edges, in a and other.
         * other: the step of s, u: the corners seen so far. */
        .macro  across
        sub     other, other, a
        movs    other, other, asr #3
        mov     apart, other, asr #1
        rsbmi   apart, apart, #0
        cmp     apart, #HALF_TEXEL
        movlo   apart, #HALF_TEXEL
        cmp     apart, #WIDEST
        movhi   apart, #WIDEST
        sub     a, a, apart, lsr #1
        add     to, a, other, lsl #3
        orr     u, a, to
        add     to, to, apart
        orr     u, u, to
        add     to, a, apart
        orr     u, u, to
        .endm

        .global gl_soft_loop
        .type   gl_soft_loop, %function
gl_soft_loop:
        ldr     r12, [r0, #GLTile_texture]
        ldr     r3, [r12, #4]
        cmp     r3, #7
        bne     gl_nearest_loop
        push    {r4-r11, lr}
        sub     sp, sp, #FRAME
        ldr     texels, [r12]
        ldr     r4, [r12, #8]
        ldr     tile, [r0]
        ldr     r3, [r0, #GLTile_color_stride]
        mov     bytes, r2
        add     edges, r1, #0x40
        mov     r3, r3, lsl #1
        mov     r2, #8
        rsb     r4, r4, #32
        sub     r6, r4, #17
        mov     r7, #1
        mov     r7, r7, lsl r6
        rsb     r8, r7, #0x10000
        sub     r8, r8, #1
        stmia   sp, {r2, r3, r4, r7}
        str     r8, [sp, #LAST_T]
        mov     COLUMNS, #0xfe
        ldr     HALVES, =0xf7de

        ldmia   bytes, {r8, r9}
        and     r8, r8, r9
        cmn     r8, #1
        beq     whole_tile
row:    ldrb    to, [bytes], #1
        cmp     to, #0
        beq     next_row
        ldr     shift, [sp, #SHIFT]
        orr     shift, shift, to, lsl #8

        ldr     a, [edges]
        ldr     other, [edges, #8]
        across

        ldr     place, [edges, #16]
        ldr     step, [edges, #24]
        ldr     to, [sp, #DOWN]
        sub     step, step, place
        mov     step, step, asr #3
        sub     place, place, to, lsr #1
        orr     u, u, place
        add     to, to, place
        orr     u, u, to
        add     to, to, step, lsl #3
        orr     u, u, to
        add     to, place, step, lsl #3
        orr     u, u, to
        ldr     to, [sp, #DOWN]
        cmp     u, #0x10000
        bhs     edge_row

        /* Both places stay inside the picture, so t and s step together. */
        add     apart, apart, to, lsl #16
        add     place, a, place, lsl #16
        add     step, other, step, lsl #16
        mvn     u, shift
        tst     u, #0xff00
        bne     part_row
        .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
        sample  place
        strh    a, [tile, #2 * \n]
        add     place, place, step
        .endr

next_row:
        ldr     u, [sp, #ROWS]
        subs    u, u, #1
        beq     done
        str     u, [sp, #ROWS]
        ldmia   edges, {r0-r4, r8-r10}
        add     r0, r0, r1
        add     r2, r2, r3
        add     r4, r4, r8
        add     r9, r9, r10
        stmia   edges, {r0-r4, r8-r10}
        ldr     u, [sp, #STRIDE]
        add     tile, tile, u
        b       row

done:   add     sp, sp, #FRAME
        pop     {r4-r11, pc}

part_row:
        .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
        tst     shift, #0x100 << \n
        beq     1f
        sample  place
        strh    a, [tile, #2 * \n]
1:      add     place, place, step
        .endr
        b       next_row

        /* Keeps both texels of a pixel inside the picture. */
t       .req r0
t_step  .req r2
s       .req r11
s_step  .req r12
held    .req lr
edge_row:
        rsb     u, apart, #0x10000
        sub     u, u, #1
        str     u, [sp, #LAST_S]
        add     apart, apart, to, lsl #16
        mov     to, tile
        add     u, sp, #SAVED
        stmia   u, {tile, edges, bytes}
        mov     s, a
        mov     s_step, other
        .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
        tst     shift, #0x100 << \n
        beq     1f
        bic     a, s, s, asr #31
        ldr     other, [sp, #LAST_S]
        bic     held, t, t, asr #31
        ldr     u, [sp, #LAST_T]
        cmp     a, other
        movhi   a, other
        cmp     held, u
        movhi   held, u
        orr     held, a, held, lsl #16
        sample  held
        strh    a, [to, #2 * \n]
1:      add     s, s, s_step
        add     t, t, t_step
        .endr
        add     u, sp, #SAVED
        ldmia   u, {tile, edges, bytes}
        b       next_row

        /* A tile with all its pixels, of an upright picture: s is the same in
         * each row, so only t moves from row to row. */
start   .req r11        /* place at the left edge */
start_down .req r12
wide    .req lr         /* from t at the left edge to t at the right */

        /* The last pixels of a row can lie up to 7 before the value at the right
         * edge. */
        .macro  corner value
        sub     to, \value, apart, lsr #17
        sub     to, to, #8
        orr     u, u, to
        add     to, \value, apart, lsr #17
        orr     u, u, to
        .endm

whole_tile:
        ldr     a, [edges, #4]
        ldr     other, [edges, #12]
        orrs    a, a, other
        bne     row
        ldr     a, [edges]
        ldr     other, [edges, #8]
        across
        ldr     to, [sp, #DOWN]
        add     apart, apart, to, lsl #16
        str     tile, [sp, #SAVED]
        str     edges, [sp, #SAVED + 4]
        str     bytes, [sp, #SAVED + 8]
        str     other, [sp, #S_STEP]
        add     r12, edges, #16
        ldmia   r12, {r0, r2, r11, lr}  /* t and its step down, left and right */
        corner  r0
        corner  r11
        rsb     other, r2, r2, lsl #3
        add     other, other, r0
        corner  other
        rsb     other, lr, lr, lsl #3
        add     other, other, r11
        corner  other
        cmp     u, #0x10000
        bhs     not_whole
        sub     u, lr, r2
        str     u, [sp, #WIDE_DOWN]
        sub     wide, r11, r0
        sub     r0, r0, apart, lsr #17
        add     start, a, r0, lsl #16
        mov     start_down, r2, lsl #16
        ldr     to, [sp, #SAVED]
        ldr     u, [sp, #STRIDE]
        sub     u, u, #16
        str     u, [sp, #STRIDE]
        orr     shift, shift, #0x700    /* the rows left */
whole_row:
        ldr     a, [sp, #S_STEP]
        mov     step, wide, asr #3
        mov     place, start
        add     step, a, step, lsl #16
        .rept   8
        sample  place
        strh    a, [to], #2
        add     place, place, step
        .endr
        ldr     other, [sp, #WIDE_DOWN]
        ldr     u, [sp, #STRIDE]
        add     start, start, start_down
        add     wide, wide, other
        add     to, to, u
        subs    shift, shift, #0x100
        bpl     whole_row
        b       done

not_whole:
        add     u, sp, #SAVED
        ldmia   u, {tile, edges, bytes}
        b       row
        .ltorg
        .size   gl_soft_loop, . - gl_soft_loop
