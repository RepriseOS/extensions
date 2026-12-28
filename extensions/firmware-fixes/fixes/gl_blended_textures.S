/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* Two pixel loops for the software GL. Both draw over what is there, weighted
 * by the alpha of the source, on an RGB565 target. They leave the same pixels
 * and the same edge values as the loops Apple's GL generates.
 *
 * void gl_blended_picture_loop(tile, varyings, coverage)
 *   an RGBA texture with bilinear filtering, its edges held, times a colour
 * void gl_blended_mask_loop(tile, varyings, coverage)
 *   a colour, its alpha times a one-byte texture without filtering
 *
 *   tile:     +0 pixels, +0xc stride in pixels, +0x1c texture
 *   texture:  +0 texels, +4 log2 of the width, +8 log2 of the height
 *   varyings: six groups of a value at the left edge, its step per row, the
 *             value at the right edge, its step per row: red, green, blue,
 *             alpha, s, t. 16.16, 1.0 is full colour or the whole texture.
 *   coverage: a byte per row, bit 0 for the leftmost pixel
 *
 * A product p of two channels becomes (p + (p >> 8)) >> 8, which is at most the
 * smaller factor. The two sides of the blend add up to 255 at most. Red and blue
 * share a register, red from bit 0 and blue from bit 16. */

        .syntax unified
        .arch   armv5te
        .arm
        .text

x       .req r0         /* texture position, 16.16 */
y       .req r1
covered .req r3
pixel   .req r4
bytes   .req r12        /* 0x00ff00ff */

        .equ    TEXELS, 0
        .equ    INNER_COLUMNS, 4        /* columns with one to their right */
        .equ    INNER_LINES, 8
        .equ    LOG_WIDTH, 12
        .equ    BYTES, 16
        .equ    LEVELS, 20              /* red, green, blue, alpha, to 255 */
        .equ    STEPS, 36               /* x, y, whether the colour changes */
        .equ    COLOR, 48               /* red, green, blue, alpha, 16.16 */
        .equ    COLOR_STEPS, 64
        .equ    LAST_COLUMN, 80
        .equ    LAST_LINE, 84
        .equ    ROWS, 88
        .equ    COVERAGE, 92
        .equ    EDGES, 96
        .equ    ROW, 100
        .equ    ROW_BYTES, 104
        .equ    LOG_HEIGHT, 108
        .equ    FRAME, 112

        /* pair = (pair + (pair >> 8)) >> 8 for both halves */
        .macro  reduce pair, t
        and     \t, bytes, \pair, lsr #8
        add     \pair, \pair, \t
        and     \pair, bytes, \pair, lsr #8
        .endm

        /* from += (to - from) * weight >> 8 for both halves */
        .macro  mix from, to, weight, t
        sub     \to, \to, \from
        mul     \t, \to, \weight
        add     \from, \t, \from, lsl #8
        and     \from, bytes, \from, lsr #8
        .endm

        .macro  clamp value
        bic     \value, \value, \value, asr #31
        cmp     \value, #0x10000
        movgt   \value, #0x10000
        .endm

        /* a colour in 0 to 1 as 0 to 255: value * 511 >> 17 */
        .macro  level value
        rsb     \value, \value, \value, lsl #9
        mov     \value, \value, lsr #17
        .endm

        /* value, limited to 0 to last */
        .macro  hold value, last
        bic     \value, \value, \value, asr #31
        cmp     \value, \last
        movgt   \value, \last
        .endm

        /* The RGBA texel at an index, of a texture at any address. */
        .macro  texel out, index, base, t
        add     \index, \base, \index, lsl #2
        ldrb    \out, [\index]
        ldrb    \t, [\index, #1]
        orr     \out, \out, \t, lsl #8
        ldrb    \t, [\index, #2]
        orr     \out, \out, \t, lsl #16
        ldrb    \t, [\index, #3]
        orr     \out, \out, \t, lsl #24
        .endm

        /* Draws red and blue in r6 and green in r7, already times their
         * alpha, over the pixel. lr = 255 less the alpha. */
        .macro  blend
        ldrh    r8, [pixel]
        and     r9, r8, #0xf800
        and     r10, r8, #0x1f
        and     r8, r8, #0x7e0
        mov     r9, r9, lsr #8
        mov     r10, r10, lsl #3
        mov     r8, r8, lsr #3
        orr     r9, r9, r9, lsr #5
        orr     r10, r10, r10, lsr #5
        orr     r8, r8, r8, lsr #6
        orr     r9, r9, r10, lsl #16
        mul     r10, r9, lr
        mul     r5, r8, lr
        reduce  r10, r9
        add     r5, r5, r5, lsr #8
        add     r6, r6, r10
        add     r7, r7, r5, lsr #8
        .endm

        .macro  store
        and     r8, r6, #0xf8
        and     r7, r7, #0xfc
        mov     r6, r6, lsr #19
        orr     r6, r6, r7, lsl #3
        orr     r6, r6, r8, lsl #8
        strh    r6, [pixel]
        .endm

        /* Goes to the next pixel of the row, or to the next row. */
        .macro  next_pixel loop
        cmp     covered, #0
        beq     1f
        add     lr, sp, #STEPS
        ldmia   lr, {r5, r6, r7}
        add     pixel, pixel, #2
        add     x, x, r5
        add     y, y, r6
        cmp     r7, #0
        beq     \loop
        bl      step_color
        b       \loop
1:
        .endm

        .macro  begin
        push    {r4-r11, lr}
        sub     sp, sp, #FRAME
        str     r2, [sp, #COVERAGE]
        str     r1, [sp, #EDGES]
        ldr     pixel, [r0]
        ldr     r5, [r0, #GLTile_color_stride]
        ldr     r6, [r0, #GLTile_texture]
        mov     r5, r5, lsl #1
        str     pixel, [sp, #ROW]
        str     r5, [sp, #ROW_BYTES]
        ldmia   r6, {r7, r8, r9}        /* texels, log2 width, log2 height */
        str     r7, [sp, #TEXELS]
        str     r8, [sp, #LOG_WIDTH]
        str     r9, [sp, #LOG_HEIGHT]
        mov     r5, #8
        str     r5, [sp, #ROWS]
        mov     r5, #0xff
        orr     r5, r5, #0xff0000
        str     r5, [sp, #BYTES]
        .endm

        /* Loads covered and the row's colour, or skips the row. r2 is left
         * with the edges. */
        .macro  begin_row skip
        ldr     r5, [sp, #COVERAGE]
        ldrb    covered, [r5], #1
        str     r5, [sp, #COVERAGE]
        cmp     covered, #0
        beq     \skip
        ldr     r2, [sp, #EDGES]
        bl      row_color
        .endm

        .macro  end_row loop
        ldr     r5, [sp, #ROWS]
        subs    r5, r5, #1
        beq     1f
        str     r5, [sp, #ROWS]
        bl      step_edges
        b       \loop
1:      add     sp, sp, #FRAME
        pop     {r4-r11, pc}
        .endm

        .global gl_blended_picture_loop
        .type   gl_blended_picture_loop, %function
gl_blended_picture_loop:
        begin
        mov     r5, #1
        mov     r6, r5, lsl r9
        mov     r5, r5, lsl r8
        sub     r6, r6, #1
        sub     r5, r5, #1
        str     r5, [sp, #LAST_COLUMN]
        str     r6, [sp, #LAST_LINE]
        tst     r7, #3
        movne   r5, #0                  /* every pixel takes the slow way */
        str     r5, [sp, #INNER_COLUMNS]
        str     r6, [sp, #INNER_LINES]
picture_row:
        begin_row picture_row_done
        ldr     r11, [sp, #LOG_WIDTH]
        ldr     r12, [sp, #LOG_HEIGHT]
        mov     lr, #0x8000
        ldr     x, [r2, #0x40]
        ldr     r5, [r2, #0x48]
        ldr     y, [r2, #0x50]
        ldr     r6, [r2, #0x58]
        sub     r5, r5, x
        sub     r6, r6, y
        mov     r5, r5, asr #3
        mov     r6, r6, asr #3
        mov     r5, r5, lsl r11
        mov     r6, r6, lsl r12
        str     r5, [sp, #STEPS]
        str     r6, [sp, #STEPS + 4]
        sub     x, x, lr, asr r11       /* half a texel back */
        sub     y, y, lr, asr r12
        mov     x, x, lsl r11
        mov     y, y, lsl r12

picture_pixel:
        movs    covered, covered, lsr #1
        bcc     picture_next
        ldmia   sp, {r2, r5, r6, r7, bytes}
        mov     r8, x, asr #16
        mov     r9, y, asr #16
        cmp     r8, r5
        cmplo   r9, r6
        bhs     picture_edge
        add     r8, r8, r9, lsl r7
        mov     r9, #4
        add     r2, r2, r8, lsl #2
        add     r9, r2, r9, lsl r7
        ldmia   r2, {r5, r6}
        ldmia   r9, {r7, r8}
picture_filter:
        cmp     r5, r6
        cmpeq   r5, r7
        cmpeq   r5, r8
        and     r2, bytes, r5           /* red and blue */
        and     r5, bytes, r5, lsr #8   /* green and alpha */
        beq     picture_color
        mov     lr, x, lsl #16
        mov     lr, lr, lsr #24
        and     r9, bytes, r6
        and     r6, bytes, r6, lsr #8
        mix     r2, r9, lr, r10
        mix     r5, r6, lr, r10
        and     r6, bytes, r7
        and     r7, bytes, r7, lsr #8
        and     r9, bytes, r8
        and     r8, bytes, r8, lsr #8
        mix     r6, r9, lr, r10
        mix     r7, r8, lr, r10
        mov     lr, y, lsl #16
        mov     lr, lr, lsr #24
        mix     r2, r6, lr, r10
        mix     r5, r7, lr, r10

picture_color:
        cmp     r5, #0x10000
        blo     picture_clear
        add     lr, sp, #LEVELS
        ldmia   lr, {r6, r7, r8, r9}
        and     r10, r2, #0xff
        and     r11, r5, #0xff
        mov     r2, r2, lsr #16
        mov     r5, r5, lsr #16
        mul     r10, r6, r10
        mul     r11, r7, r11
        mul     r2, r8, r2
        mul     r5, r9, r5
        add     r2, r10, r2, lsl #16
        add     r5, r5, r5, lsr #8
        add     r11, r11, r11, lsr #8
        mov     lr, r5, lsr #8          /* the alpha */
        mov     r11, r11, lsr #8
        reduce  r2, r10
        mul     r6, r2, lr
        mul     r7, r11, lr
        rsb     lr, lr, #255
        reduce  r6, r10
        add     r7, r7, r7, lsr #8
        cmp     lr, #1
        mov     r7, r7, lsr #8
        beq     picture_store           /* nothing left of the pixel */
picture_blend:
        blend
picture_store:
        store
picture_next:
        next_pixel picture_pixel
picture_row_done:
        end_row picture_row

picture_clear:
        mov     r6, #0
        mov     r7, #0
        mov     lr, #255
        b       picture_blend

        /* A pixel at the texture's edge: r8 column, r9 line. */
picture_edge:
        ldr     r5, [sp, #LAST_COLUMN]
        ldr     r6, [sp, #LAST_LINE]
        add     r10, r8, #1
        add     r11, r9, #1
        hold    r8, r5
        hold    r10, r5
        hold    r9, r6
        hold    r11, r6
        mov     r9, r9, lsl r7
        mov     r11, r11, lsl r7
        add     r5, r8, r9
        add     r6, r10, r9
        add     r7, r8, r11
        add     r8, r10, r11
        texel   r9, r5, r2, lr
        texel   r10, r6, r2, lr
        texel   r11, r7, r2, lr
        mov     r5, r9
        mov     r6, r10
        texel   r9, r8, r2, lr
        mov     r7, r11
        mov     r8, r9
        b       picture_filter
        .size   gl_blended_picture_loop, . - gl_blended_picture_loop

        .global gl_blended_mask_loop
        .type   gl_blended_mask_loop, %function
gl_blended_mask_loop:
        begin
mask_row:
        begin_row mask_row_done
        ldr     x, [r2, #0x40]
        ldr     r5, [r2, #0x48]
        ldr     y, [r2, #0x50]
        ldr     r6, [r2, #0x58]
        sub     r5, r5, x
        sub     r6, r6, y
        mov     r5, r5, asr #3
        mov     r6, r6, asr #3
        str     r5, [sp, #STEPS]
        str     r6, [sp, #STEPS + 4]

mask_pixel:
        movs    covered, covered, lsr #1
        bcc     mask_next
        orr     r7, x, y
        mov     r5, x
        mov     r6, y
        cmp     r7, #0x10000
        bhs     mask_edge
mask_texel:
        ldr     r2, [sp, #TEXELS]
        ldr     r7, [sp, #LOG_WIDTH]
        ldr     r8, [sp, #LOG_HEIGHT]
        mov     r5, r5, lsl r7
        mov     r6, r6, lsl r8
        mov     r6, r6, asr #16
        add     r2, r2, r5, asr #16
        add     r2, r2, r6, lsl r7
        ldrb    r5, [r2]
        ldr     bytes, [sp, #BYTES]
        cmp     r5, #0
        beq     mask_clear
        add     lr, sp, #LEVELS
        ldmia   lr, {r6, r7, r8, r9}
        mul     r5, r9, r5
        orr     r8, r6, r8, lsl #16
        add     r5, r5, r5, lsr #8
        mov     lr, r5, lsr #8          /* the alpha */
        mul     r6, r8, lr
        mul     r7, lr, r7
        rsb     lr, lr, #255
        reduce  r6, r10
        add     r7, r7, r7, lsr #8
        cmp     lr, #1
        mov     r7, r7, lsr #8
        beq     mask_store              /* nothing left of the pixel */
mask_blend:
        blend
mask_store:
        store
mask_next:
        next_pixel mask_pixel
mask_row_done:
        end_row mask_row

mask_clear:
        mov     r6, #0
        mov     r7, #0
        mov     lr, #255
        b       mask_blend

mask_edge:
        mov     r7, #0x10000
        sub     r7, r7, #1
        hold    r5, r7
        hold    r6, r7
        b       mask_texel
        .size   gl_blended_mask_loop, . - gl_blended_mask_loop

/* Sets the colour, its steps and its levels for a row. r2 = the edges. Uses
 * r0 and r5 to r12. */
row_color:
        ldr     r5, [r2, #0x00]
        ldr     r6, [r2, #0x10]
        ldr     r7, [r2, #0x20]
        ldr     r8, [r2, #0x30]
        ldr     r9, [r2, #0x08]
        ldr     r10, [r2, #0x18]
        ldr     r11, [r2, #0x28]
        ldr     r12, [r2, #0x38]
        sub     r9, r9, r5
        sub     r10, r10, r6
        sub     r11, r11, r7
        sub     r12, r12, r8
        mov     r9, r9, asr #3
        mov     r10, r10, asr #3
        mov     r11, r11, asr #3
        mov     r12, r12, asr #3
        add     r0, sp, #COLOR
        stmia   r0, {r5-r12}
        orr     r9, r9, r10
        orr     r9, r9, r11
        orr     r9, r9, r12
        str     r9, [sp, #STEPS + 8]
set_levels:
        orr     r9, r5, r6
        orr     r9, r9, r7
        orr     r9, r9, r8
        cmp     r9, #0x10000
        blo     1f
        clamp   r5
        clamp   r6
        clamp   r7
        clamp   r8
1:      level   r5
        level   r6
        level   r7
        level   r8
        add     r9, sp, #LEVELS
        stmia   r9, {r5, r6, r7, r8}
        bx      lr

/* Moves the colour a pixel on. */
step_color:
        add     r2, sp, #COLOR
        ldmia   r2, {r5-r12}
        add     r5, r5, r9
        add     r6, r6, r10
        add     r7, r7, r11
        add     r8, r8, r12
        stmia   r2, {r5, r6, r7, r8}
        b       set_levels

/* Moves the edges and the target a row on. */
step_edges:
        ldr     r2, [sp, #EDGES]
        mov     r9, #6
1:      ldmia   r2, {r5, r6, r7, r8}
        subs    r9, r9, #1
        add     r5, r5, r6
        add     r7, r7, r8
        stmia   r2!, {r5, r6, r7, r8}
        bne     1b
        ldr     pixel, [sp, #ROW]
        ldr     r5, [sp, #ROW_BYTES]
        add     pixel, pixel, r5
        str     pixel, [sp, #ROW]
        bx      lr
        .section .note.GNU-stack, "", %progbits
