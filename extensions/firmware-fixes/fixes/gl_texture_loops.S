/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's software GL fills 8 by 8 pixel tiles. Cover Flow and Now Playing
 * register fixed loops for opaque RGB565 textures, one with bilinear filtering
 * and one that takes the nearest texel. Apple's bilinear loop rebuilds its
 * constants and spills two registers for every pixel. These loops take the
 * same arguments and leave the same pixels. They leave the same edge values
 * too, but for the path of gl_nearest_loop for whole tiles. Nothing reads the
 * edge values after a loop.
 *
 * void gl_bilinear_loop(tile, varyings, coverage)
 * void gl_nearest_loop(tile, varyings, coverage)
 *   tile:     +0 pixels, +0xc stride in pixels, +0x1c texture
 *   texture:  +0 pixels, +4 log2 of the width, +8 log2 of the height
 *   varyings: +0x40 four pairs of a value and its step per row: s at the left
 *             edge, s at the right, t at the left, t at the right. 16.16, 1.0
 *             is the whole texture.
 *   coverage: a byte per row, bit 0 for the leftmost pixel */

#include "osos-2.0.5.h"

        .syntax unified
        .arch   armv5te
        .arm
        .text

x       .req r0         /* texel position, 16.16, half a texel back */
y       .req r1
to      .req r2
covered .req r3
SPREAD  .req r4         /* a pixel with green in the upper half: five free bits */
ROUND   .req r5         /* above each channel */
texels  .req r6
shift   .req r7         /* log2 of the bytes in a texture row */
a       .req r8
e       .req r9
c       .req r10
d       .req r11
wx      .req r12
wy      .req lr

        .equ    X_STEP, 0               /* X_STEP and Y_STEP load together */
        .equ    Y_STEP, 4
        .equ    ROW_BYTES, 8
        .equ    LAST_COLUMN, 12
        .equ    LAST_ROW, 16
        .equ    ROWS, 20
        .equ    COVERAGE, 24
        .equ    EDGES, 28
        .equ    ROW, 32
        .equ    STRIDE, 36
        .equ    LOG_HEIGHT, 40
        .equ    FRAME, 44

        .macro  spread pixel
        orr     \pixel, \pixel, \pixel, lsl #16
        and     \pixel, \pixel, SPREAD
        .endm

        /* from = from * (32 - weight) + to * weight, all channels at once.
         * Green and blue round to the nearest value, red adds 1 of 32. */
        .macro  mix from, to, weight
        sub     \to, \to, \from
        add     \from, ROUND, \from, lsl #5
        mla     \from, \to, \weight, \from
        and     \from, SPREAD, \from, lsr #5
        .endm

        /* Bits 11 to 15, stretched from 0..31 to 0..32. */
        .macro  weight out, position
        mov     \out, \position, lsl #16
        mov     \out, \out, lsr #27
        cmp     \out, #7
        addhs   \out, \out, #1
        .endm

        /* a: the texel's address, c: bytes to the texel below. */
        .macro  sample column, line
        ldrh    e, [a, #2]
        ldrh    d, [a], c
        ldrh    c, [a]
        ldrh    a, [a, #2]
        weight  wy, \line
        weight  wx, \column
        spread  d
        spread  c
        mix     d, c, wy
        spread  e
        spread  a
        mix     e, a, wy
        mix     d, e, wx
        orr     d, d, d, lsr #16
        strh    d, [to]
        .endm

        .macro  advance
        ldmia   sp, {a, e}
        add     to, to, #2
        add     x, x, a
        add     y, y, e
        .endm

        .global gl_bilinear_loop
        .type   gl_bilinear_loop, %function
gl_bilinear_loop:
        push    {r4-r11, lr}
        sub     sp, sp, #FRAME
        add     r1, r1, #0x40
        ldr     r3, [r0]
        ldr     r4, [r0, #0xc]
        ldr     r5, [r0, #0x1c]
        mov     r4, r4, lsl #1
        ldmia   r5, {r6, r7, r8}        /* texels, log2 of width and height */
        str     r1, [sp, #EDGES]
        str     r2, [sp, #COVERAGE]
        str     r3, [sp, #ROW]
        str     r4, [sp, #STRIDE]
        str     r8, [sp, #LOG_HEIGHT]
        mov     r0, #1
        mov     r1, r0, lsl r7
        mov     r2, r0, lsl r8
        sub     r1, r1, #1
        sub     r2, r2, #1
        mov     r1, r1, lsl #16
        mov     r2, r2, lsl #16
        str     r1, [sp, #LAST_COLUMN]
        str     r2, [sp, #LAST_ROW]
        add     shift, shift, #1
        mov     r1, r0, lsl shift
        str     r1, [sp, #ROW_BYTES]
        mov     r0, #8
        str     r0, [sp, #ROWS]
        ldr     SPREAD, =0x07e0f81f
        ldr     ROUND, =0x02000810

row:    ldr     r12, [sp, #COVERAGE]
        ldrb    covered, [r12], #1
        str     r12, [sp, #COVERAGE]
        cmp     covered, #0
        beq     next_row
        ldr     r12, [sp, #EDGES]
        ldr     to, [sp, #ROW]
        ldr     x, [r12]
        ldr     a, [r12, #8]
        ldr     y, [r12, #16]
        ldr     e, [r12, #24]
        sub     a, a, x
        sub     e, e, y
        mov     a, a, asr #3
        mov     e, e, asr #3
        sub     r12, shift, #1
        ldr     lr, [sp, #LOG_HEIGHT]
        mov     x, x, lsl r12
        mov     a, a, lsl r12
        mov     y, y, lsl lr
        mov     e, e, lsl lr
        sub     x, x, #0x8000
        sub     y, y, #0x8000
        stmia   sp, {a, e}

        /* The short loop needs the first and last pixel inside the texture,
         * and steps small enough for the sums not to wrap. */
        add     c, a, #(1 << 27)
        cmp     c, #(1 << 28)
        addlo   c, e, #(1 << 27)
        cmplo   c, #(1 << 28)
        bhs     edge_first
        ldr     c, [sp, #LAST_COLUMN]
        ldr     d, [sp, #LAST_ROW]
        rsb     a, a, a, lsl #3
        rsb     e, e, e, lsl #3
        add     a, a, x
        add     e, e, y
        cmp     x, c
        cmplo   a, c
        cmplo   y, d
        cmplo   e, d
        bhs     edge_first

        movs    covered, covered, lsr #1
        bcc     inside_next
inside: mov     a, y, lsr #16
        add     a, texels, a, lsl shift
        mov     e, x, lsr #16
        add     a, a, e, lsl #1
        ldr     c, [sp, #ROW_BYTES]
        sample  x, y
inside_next:
        advance
        movs    covered, covered, lsr #1
        bcs     inside
        bne     inside_next

next_row:
        ldr     r12, [sp, #ROWS]
        subs    r12, r12, #1
        beq     done
        str     r12, [sp, #ROWS]
        ldr     r12, [sp, #EDGES]
        ldmia   r12, {r0-r3, r8-r11}
        add     r0, r0, r1
        add     r2, r2, r3
        add     r8, r8, r9
        add     r10, r10, r11
        stmia   r12, {r0-r3, r8-r11}
        ldr     r0, [sp, #ROW]
        ldr     r1, [sp, #STRIDE]
        add     r0, r0, r1
        str     r0, [sp, #ROW]
        b       row

done:   add     sp, sp, #FRAME
        pop     {r4-r11, pc}

        /* Clamps each position. On the last column and row the weight is 0, so
         * the texel past it has no effect. */
edge_first:
        movs    covered, covered, lsr #1
        bcc     edge_next
edge:   bic     wx, x, x, asr #31
        ldr     c, [sp, #LAST_COLUMN]
        cmp     wx, c
        movhs   wx, c
        bic     wy, y, y, asr #31
        ldr     d, [sp, #LAST_ROW]
        ldr     c, [sp, #ROW_BYTES]
        cmp     wy, d
        movhs   wy, d
        movhs   c, #0
        mov     a, wy, lsr #16
        add     a, texels, a, lsl shift
        mov     e, wx, lsr #16
        add     a, a, e, lsl #1
        sample  wx, wy
edge_next:
        advance
        movs    covered, covered, lsr #1
        bcs     edge
        bne     edge_next
        b       next_row
        .ltorg
        .size   gl_bilinear_loop, . - gl_bilinear_loop

        /* The nearest loop's registers. x, y, to and covered are the same. */
x_step  .req r4
y_step  .req r5
y_shift .req r7
width   .req r8         /* log2 of the texels in a row */
u       .req r9
v       .req r10
tile    .req r11
edges   .req r12
bytes   .req lr         /* the coverage bytes */

        .equ    N_ROWS, 0
        .equ    N_STRIDE, 4
        .equ    N_FRAME, 8

        /* v: the texel at u, v. */
        .macro  texel
        add     v, u, v, lsl width
        add     v, v, v
        ldrh    v, [texels, v]
        .endm

        .macro  texel_inside
        mov     v, y, lsr y_shift
        mov     u, x, lsr #16
        texel
        .endm

        /* 0 to 0xffff, so 1.0 and more is the last texel. */
        .macro  clamp out, position
        bic     \out, \position, \position, asr #31
        cmp     \out, #0x10000
        movhs   \out, #0x10000
        subhs   \out, \out, #1
        .endm

        .global gl_nearest_loop
        .type   gl_nearest_loop, %function
gl_nearest_loop:
        push    {r4-r11, lr}
        ldmia   r2, {r3, r4}
        and     r3, r3, r4
        cmn     r3, #1
        beq     whole_tile
near_any:
        sub     sp, sp, #N_FRAME
        add     edges, r1, #0x40
        mov     bytes, r2
        ldr     tile, [r0]
        ldr     r3, [r0, #0xc]
        ldr     r4, [r0, #0x1c]
        mov     r3, r3, lsl #1
        ldmia   r4, {r6, r7, r8}        /* texels, log2 of width and height */
        rsb     r4, r8, #16
        mov     width, r7
        mov     y_shift, r4
        mov     r2, #8
        stmia   sp, {r2, r3}

near_row:
        ldrb    covered, [bytes], #1
        cmp     covered, #0
        beq     near_next_row
        ldr     x, [edges]
        ldr     x_step, [edges, #8]
        ldr     y, [edges, #16]
        ldr     y_step, [edges, #24]
        sub     x_step, x_step, x
        sub     y_step, y_step, y
        mov     x_step, x_step, asr #3
        mov     y_step, y_step, asr #3
        mov     to, tile
        orr     u, x, y
        add     v, x, x_step, lsl #3
        orr     u, u, v
        add     v, y, y_step, lsl #3
        orr     u, u, v
        cmp     u, #0x10000
        bhs     near_edge_first

        mov     x, x, lsl width
        mov     x_step, x_step, lsl width
        cmp     covered, #0xff
        bne     near_partial
        .rept   8
        texel_inside
        strh    v, [to], #2
        add     x, x, x_step
        add     y, y, y_step
        .endr

near_next_row:
        ldr     u, [sp, #N_ROWS]
        subs    u, u, #1
        beq     near_done
        str     u, [sp, #N_ROWS]
        ldmia   edges, {r0-r5, r9, r10}
        add     r0, r0, r1
        add     r2, r2, r3
        add     r4, r4, r5
        add     r9, r9, r10
        stmia   edges, {r0-r5, r9, r10}
        ldr     u, [sp, #N_STRIDE]
        add     tile, tile, u
        b       near_row

near_done:
        add     sp, sp, #N_FRAME
        pop     {r4-r11, pc}

near_skip:
        add     to, to, #2
        add     x, x, x_step
        add     y, y, y_step
near_partial:
        movs    covered, covered, lsr #1
        bcc     1f
        texel_inside
        strh    v, [to]
1:      bne     near_skip
        b       near_next_row

near_edge_skip:
        add     to, to, #2
        add     x, x, x_step
        add     y, y, y_step
near_edge_first:
        movs    covered, covered, lsr #1
        bcc     2f
        clamp   v, y
        clamp   u, x
        mov     v, v, lsr y_shift
        mov     u, u, lsl width
        mov     u, u, lsr #16
        texel
        strh    v, [to]
        cmp     covered, #0
2:      bne     near_edge_skip
        b       near_next_row

        /* A tile with all its pixels, of an upright picture 128 texels wide:
         * s is the same in each row. A position inside the texture has 16
         * bits, so t and s share a word and step together. */
place   .req r1         /* t in the upper half, s in the lower */
step    .req r2
s_left  .req r3
column  .req r4
s_step  .req r5
COLUMNS .req r6         /* 0xfe */
t_left  .req r7
t_left_down .req r8
t_right .req r9
t_right_down .req r10
rows_shift .req r11     /* rows left from bit 8. A shift takes the low byte. */
at      .req r12
texel_0 .req lr

        /* The last pixels of a row can lie up to 7 before the value at the right
         * edge. */
        .macro  corner value
        orr     r11, r11, \value
        sub     r12, \value, #8
        orr     r11, r11, r12
        .endm

whole_tile:
        ldr     r3, [r0, #GLTile_texture]
        ldr     r3, [r3, #4]
        cmp     r3, #7
        bne     near_any
        add     r3, r1, #0x40
        ldmia   r3, {r3-r10}
        orrs    r12, r4, r6             /* the steps of s per row */
        bne     near_any
        sub     s_step, s_step, s_left
        mov     s_step, s_step, asr #3
        rsb     r11, s_step, s_step, lsl #3
        add     r11, r11, s_left        /* the last pixel */
        orr     r11, r11, s_left
        corner  t_left
        corner  t_right
        rsb     r4, t_left_down, t_left_down, lsl #3
        rsb     r6, t_right_down, t_right_down, lsl #3
        add     r4, r4, t_left
        add     r6, r6, t_right
        corner  r4
        corner  r6
        cmp     r11, #0x10000
        bhs     near_any

        ldr     lr, [r0, #GLTile_texture]
        ldr     r12, [r0, #GLTile_color_stride]
        ldr     r11, [lr, #8]           /* log2 of the height */
        ldr     texel_0, [lr]
        ldr     r0, [r0]
        sub     r12, r12, #8
        mov     r12, r12, lsl #1
        str     r12, [sp, #-4]!
        rsb     rows_shift, r11, #(32 + (7 << 8))
        mov     COLUMNS, #0xfe
whole_row:
        sub     step, t_right, t_left
        mov     step, step, asr #3
        orr     place, s_left, t_left, lsl #16
        add     step, s_step, step, lsl #16
        .rept   7
        mov     at, place, lsr rows_shift
        and     column, COLUMNS, place, lsr #8
        orr     at, column, at, lsl #8
        ldrh    at, [texel_0, at]
        add     place, place, step
        strh    at, [r0], #2
        .endr
        mov     at, place, lsr rows_shift
        and     column, COLUMNS, place, lsr #8
        orr     at, column, at, lsl #8
        ldrh    at, [texel_0, at]
        ldr     column, [sp]
        add     t_left, t_left, t_left_down
        strh    at, [r0], #2
        add     t_right, t_right, t_right_down
        add     r0, r0, column
        subs    rows_shift, rows_shift, #0x100
        bpl     whole_row
        add     sp, sp, #4
        pop     {r4-r11, pc}
        .size   gl_nearest_loop, . - gl_nearest_loop
