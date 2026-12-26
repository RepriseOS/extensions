/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* A pixel loop for the software GL: a one-byte grey texture with bilinear
 * filtering that repeats at its edges, times a colour that changes across the
 * triangle, on an RGB565 target. The loop Apple generates for this filters the
 * grey three times, once per channel, and keeps its values in memory. This
 * leaves the same pixels and the same edge values.
 *
 * void gl_lit_texture_loop(tile, varyings, coverage)
 *   tile:     +0 pixels, +0xc stride in pixels, +0x1c texture
 *   texture:  +0 texels, +4 log2 of the width, +8 log2 of the height
 *   varyings: six groups of a value at the left edge, its step per row, the
 *             value at the right edge, its step per row: red, green, blue,
 *             alpha, s, t. 16.16, 1.0 is full colour or the whole texture.
 *   coverage: a byte per row, bit 0 for the leftmost pixel */

        .syntax unified
        .arch   armv5te
        .arm
        .text

x       .req r0         /* texel position, 16.16, half a texel back */
y       .req r1
texels  .req r2
covered .req r3
pixel   .req r4
columns .req r5         /* the width less 1 */
lines   .req r6
shift   .req r7         /* log2 of the width */
p       .req r8
q       .req r9
m       .req r10
n       .req r11
e       .req r12
w       .req lr

        /* The colour of the row: red, green, blue and their steps per pixel.
         * In a row of one colour the first word has red from bit 16 and blue
         * from bit 0, as 0 to 255, and the second has green. */
        .equ    COLOR, 0
        .equ    COLOR_STEP, 12
        .equ    X_STEP, 24
        .equ    Y_STEP, 28
        .equ    ROWS, 32
        .equ    COVERAGE, 36
        .equ    EDGES, 40
        .equ    ROW, 44
        .equ    ROW_BYTES, 48
        .equ    LOG_HEIGHT, 52
        .equ    BYTES, 56                /* 0x00ff00ff */
        .equ    FRAME, 60

        /* a colour in 0 to 1 as 0 to 255: value * 511 >> 17 */
        .macro  level value
        rsb     \value, \value, \value, lsl #9
        mov     \value, \value, lsr #17
        .endm

        .macro  clamp value
        bic     \value, \value, \value, asr #31
        cmp     \value, #0x10000
        movgt   \value, #0x10000
        .endm

        /* from += (to - from) * weight >> 8 */
        .macro  mix from, to, weight, scratch
        sub     \to, \to, \from
        mul     \scratch, \to, \weight
        add     \from, \from, \scratch, asr #8
        .endm

        /* e = the filtered grey, 0 to 255 */
        .macro  filter
        and     p, lines, y, lsr #16
        add     q, y, #0x10000
        and     q, lines, q, lsr #16
        add     p, texels, p, lsl shift
        add     q, texels, q, lsl shift
        add     n, x, #0x10000
        and     m, columns, x, lsr #16
        and     n, columns, n, lsr #16
        ldrb    e, [p, m]
        ldrb    p, [p, n]
        ldrb    w, [q, m]
        ldrb    q, [q, n]
        cmp     e, p
        cmpeq   e, w
        cmpeq   e, q
        beq     1f
        mov     m, x, lsl #16
        mov     m, m, lsr #24
        mix     e, p, m, n
        mix     w, q, m, n
        mov     m, y, lsl #16
        mov     m, m, lsr #24
        mix     e, w, m, n
1:
        .endm

        /* p = red and blue, q = green: times the grey in e, to the pixel. A
         * product p becomes (p + (p >> 8)) >> 8. */
        .macro  shade
        mul     m, p, e
        mul     n, q, e
        ldr     q, [sp, #BYTES]
        add     n, n, n, lsr #8
        and     p, q, m, lsr #8
        add     w, m, p
        and     p, w, #0xf8000000
        and     n, n, #0xfc00
        and     w, w, #0xf800
        mov     p, p, lsr #16
        orr     p, p, n, lsr #5
        orr     p, p, w, lsr #11
        strh    p, [pixel]
        .endm

        .macro  next_texel
        ldr     p, [sp, #X_STEP]
        ldr     q, [sp, #Y_STEP]
        add     pixel, pixel, #2
        add     x, x, p
        add     y, y, q
        .endm

        .macro  next_color
        ldmia   sp, {p, q, m, n, e, w}
        add     p, p, n
        add     q, q, e
        add     m, m, w
        stmia   sp, {p, q, m}
        .endm

        .global gl_lit_texture_loop
        .type   gl_lit_texture_loop, %function
gl_lit_texture_loop:
        push    {r4-r11, lr}
        sub     sp, sp, #FRAME
        str     r2, [sp, #COVERAGE]
        str     r1, [sp, #EDGES]
        mov     w, r1
        ldr     pixel, [r0]
        ldr     p, [r0, #GLTile_color_stride]
        ldr     q, [r0, #GLTile_texture]
        mov     p, p, lsl #1
        str     pixel, [sp, #ROW]
        str     p, [sp, #ROW_BYTES]
        ldr     texels, [q]
        ldr     shift, [q, #4]
        ldr     p, [q, #8]
        mov     m, #1
        str     p, [sp, #LOG_HEIGHT]
        mov     columns, m, lsl shift
        mov     lines, m, lsl p
        sub     columns, columns, #1
        sub     lines, lines, #1
        mov     p, #8
        str     p, [sp, #ROWS]
        mov     p, #0xff
        orr     p, p, #0xff0000
        str     p, [sp, #BYTES]

row:    /* w = varyings */
        ldr     q, [sp, #COVERAGE]
        ldrb    covered, [q], #1
        str     q, [sp, #COVERAGE]
        cmp     covered, #0
        beq     row_done

        ldr     p, [sp, #LOG_HEIGHT]
        mov     e, #0x8000
        ldr     x, [w, #0x40]
        ldr     m, [w, #0x48]
        ldr     y, [w, #0x50]
        ldr     n, [w, #0x58]
        sub     m, m, x
        sub     n, n, y
        mov     m, m, asr #3
        mov     n, n, asr #3
        mov     m, m, lsl shift
        mov     n, n, lsl p
        str     m, [sp, #X_STEP]
        str     n, [sp, #Y_STEP]
        sub     x, x, e, asr shift
        sub     y, y, e, asr p
        mov     x, x, lsl shift
        mov     y, y, lsl p

        ldr     p, [w, #0x00]
        ldr     q, [w, #0x10]
        ldr     m, [w, #0x20]
        ldr     n, [w, #0x08]
        ldr     e, [w, #0x18]
        ldr     w, [w, #0x28]
        sub     n, n, p
        sub     e, e, q
        sub     w, w, m
        mov     n, n, asr #3
        mov     e, e, asr #3
        mov     w, w, asr #3
        stmia   sp, {p, q, m, n, e, w}
        orr     n, n, e
        orrs    n, n, w
        bne     shaded_pixel

        clamp   p
        clamp   q
        clamp   m
        level   p
        level   q
        level   m
        orr     p, m, p, lsl #16
        stmia   sp, {p, q}
even_pixel:
        movs    covered, covered, lsr #1
        bcc     even_next
        filter
        ldmia   sp, {p, q}
        shade
        cmp     covered, #0
        beq     row_done
even_next:
        next_texel
        b       even_pixel

shaded_pixel:
        movs    covered, covered, lsr #1
        bcc     shaded_next
        filter
        ldmia   sp, {p, q, m}
        orr     n, p, q
        orr     n, n, m
        cmp     n, #0x10000
        bhs     shaded_clamp            /* below 0, or 1 and more */
shaded_level:
        level   p
        level   q
        level   m
        orr     p, m, p, lsl #16
        shade
        cmp     covered, #0
        beq     row_done
shaded_next:
        next_color
        next_texel
        b       shaded_pixel
shaded_clamp:
        clamp   p
        clamp   q
        clamp   m
        b       shaded_level

row_done:
        ldr     p, [sp, #ROWS]
        subs    p, p, #1
        beq     done
        str     p, [sp, #ROWS]
        ldr     w, [sp, #EDGES]
        mov     e, #6
1:      ldmia   w, {p, q, m, n}
        subs    e, e, #1
        add     p, p, q
        add     m, m, n
        stmia   w!, {p, q, m, n}
        bne     1b
        ldr     pixel, [sp, #ROW]
        ldr     p, [sp, #ROW_BYTES]
        ldr     w, [sp, #EDGES]
        add     pixel, pixel, p
        str     pixel, [sp, #ROW]
        b       row

done:
        add     sp, sp, #FRAME
        pop     {r4-r11, pc}
        .size   gl_lit_texture_loop, . - gl_lit_texture_loop
        .section .note.GNU-stack, "", %progbits
