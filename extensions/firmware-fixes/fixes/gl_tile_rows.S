/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* Apple's software GL draws a polygon or a triangle in rows of tiles, 8 by 8
 * pixels each. For a tile it works out 1/w at the four corners, multiplies
 * each value of the corners by it, and does so again for the corners it has
 * from the tile before. These take over the loop along a row. They keep the
 * right side of a tile as the left side of the next. The upper and the lower
 * end of a side are the same where the values change only across. Before a
 * loop for a plain texture only the texture position is worked out.
 *
 * Both start in place of the branch into Apple's loop, with Apple's registers
 * and stack, and go on behind the loop. A tile with a choice of texture sizes
 * goes to Apple's loop.
 *
 * In a frame of Cover Flow gl_polygon_tiles gives the row to cover_tiles_row first.
 * gl_triangle_tiles has the depths of its tiles written before it draws. */


        .syntax unified
        .arch   armv5te
        .arm
        .text

        /* The planes: value, step to the next tile, step down a tile and the
         * same once more, for w, the depth, and each value times w. The depth
         * steps by a pixel. */
        .equ    W, 0
        .equ    W_ACROSS, 4
        .equ    W_DOWN, 8
        .equ    DEPTH, 16
        .equ    DEPTH_ACROSS, 20
        .equ    VALUES, 32
        .equ    X, 176

        /* The part of Apple's stack from the coverage of a tile. The values
         * for the pixel loop lie below it. */
        .equ    END, 8
        .equ    WHOLE_END, 16
        .equ    WHOLE, 20
        .equ    MOST_VALUES, 9
        .equ    SIDES, 16 * MOST_VALUES

        .equ    SPANS, 8 * MOST_VALUES

tile    .req r4
frame   .req r5
planes  .req r6
missed  .req r7         /* 0: `before` has the left side. Else 1 more than the
                         * tiles the values have fallen behind. */
first   .req r8         /* of the values to work out */
color   .req r9         /* bytes from tile to tile */
depth   .req r10

        .global gl_polygon_tiles
        .type   gl_polygon_tiles, %function
gl_polygon_tiles:
        ldr     r0, =cover_tiles_drawing
        ldr     r0, [r0]
        cmp     r0, #0
        beq     1f
        mov     r0, r4
        add     r1, sp, #196
        add     r2, sp, #152
        add     r3, sp, #320
        ldr     r12, =cover_tiles_row
        blx     r12
        cmp     r0, #0
        ldrne   pc, =SITE_GLTile_FillPolygon_TilesDone
1:
        ldrh    r0, [r4, #GLTile_mipmaps]
        cmp     r0, #0
        ldrne   pc, =SITE_GLTile_FillPolygon_Tiles
        ldr     lr, =SITE_GLTile_FillPolygon_TilesDone
        add     r0, sp, #152
        add     r1, sp, #320
        add     r3, sp, #196
        b       tiles

        .global gl_triangle_tiles
        .type   gl_triangle_tiles, %function
gl_triangle_tiles:
        ldr     r0, =cover_tiles_drawing
        ldr     r0, [r0]
        cmp     r0, #0
        beq     1f
        mov     r0, r4
        ldr     r1, [sp, #168]
        ldr     r2, [sp, #(336 + X)]
        ldr     r12, =cover_tiles_spread_row
        blx     r12
1:
        ldrh    r0, [r4, #GLTile_mipmaps]
        cmp     r0, #0
        ldrne   pc, =SITE_GLTile_FillTriangle_Tiles
        ldr     lr, =SITE_GLTile_FillTriangle_TilesDone
        ldr     r2, [sp, #168]
        add     r0, sp, #156
        add     r1, sp, #336
        str     r2, [r0, #END]
        add     r3, sp, #196

tiles:  push    {r3-r11, lr}
        sub     sp, sp, #SPANS
        mov     frame, r0
        mov     planes, r1
        ldrh    r0, [tile, #GLTile_color_shift]
        ldrh    r1, [tile, #GLTile_depth_shift]
        ldr     r2, [tile, #GLTile_draw_function]
        mov     color, #8
        mov     depth, #64
        mov     color, color, lsl r0
        mov     depth, depth, lsl r1
        ldr     r3, =gl_linear_loop
        ldr     r12, =gl_near_loop
        cmp     r2, r3
        cmpne   r2, r12
        moveq   first, #4
        movne   first, #0
        mov     missed, #1
        b       check

next:   ldmia   planes, {r0, r1}
        ldr     r2, [planes, #DEPTH]
        ldr     r3, [planes, #DEPTH_ACROSS]
        add     r0, r0, r1
        add     r2, r2, r3, lsl #3
        str     r0, [planes, #W]
        str     r2, [planes, #DEPTH]
        ldr     r0, [tile, #GLTile_color]
        ldr     r1, [tile, #GLTile_depth]
        ldr     r2, [planes, #X]
        add     r0, r0, color
        add     r1, r1, depth
        add     r2, r2, #8
        str     r0, [tile, #GLTile_color]
        str     r1, [tile, #GLTile_depth]
        str     r2, [planes, #X]

check:  ldr     r12, [planes, #X]
        ldr     r2, [frame, #END]
        ldr     r3, [frame, #WHOLE]
        cmp     r12, r2
        bge     done
        ldr     r2, [frame, #WHOLE_END]
        mov     r0, tile
        mov     r1, planes
        cmp     r12, r3
        blt     1f
        cmp     r12, r2
        bge     1f
        ldr     r12, [tile, #GLTile_cover_tile_function]
        mov     r2, frame
        blx     r12
        b       2f
1:      ldr     r12, [tile, #GLTile_cover_spans_function]
        ldr     r2, [sp, #SPANS]
        mov     r3, frame
        blx     r12
2:      cmp     r0, #0
        bne     visible
        cmp     missed, #0
        moveq   missed, #1
        add     missed, missed, #1
        b       next

visible:
        ldr     r0, [planes, #W]
        subs    r11, missed, #1
        blpl    side
        ldr     r0, [planes, #W]
        ldr     r1, [planes, #W_ACROSS]
        mov     r11, #1
        add     r0, r0, r1
        bl      side
        mov     missed, #0
        ldr     r12, [tile, #GLTile_draw_function]
        mov     r0, tile
        sub     r1, frame, #SIDES
        mov     r2, frame
        blx     r12
        b       next

done:   add     sp, sp, #(SPANS + 4)
        pop     {r4-r11, pc}

        /* Steps the values by r11 tiles and works them out at that side of a
         * tile, where w is r0 at its top. What was the right side is the left
         * side then. `before` is at the stack pointer. */
side:   push    {r4-r10, lr}
        ldr     r3, [tile, #GLTile_varying_count]
        subs    r3, r3, first
        pople   {r4-r10, pc}
        mov     r9, r0
        ldr     r2, =ADDR_GLFixed_Invert /* changes r0 */
        ldr     r1, [planes, #W_DOWN]
        blx     r2
        mov     r10, r0
        cmp     r1, #0
        addne   r0, r9, r1
        blxne   r2
        mov     r9, r0
        add     r0, planes, #VALUES
        sub     r1, frame, #SIDES
        add     r2, sp, #32
        add     r0, r0, first, lsl #4
        add     r1, r1, first, lsl #4
        add     r2, r2, first, lsl #3
        /* r0 plane, r1 sides, r2 before, r3 values left, r9 1/w at the bottom,
         * r10 at the top, r11 tiles to step */
1:      ldmia   r0, {r4, r5, r6}
        mla     r4, r5, r11, r4
        smull   r12, lr, r4, r10
        str     r4, [r0], #16
        mov     r12, r12, lsr #16
        orr     r12, r12, lr, lsl #16
        teq     r6, #0
        teqeq   r9, r10
        moveq   lr, #0
        beq     2f
        add     r4, r4, r6
        smull   r5, lr, r4, r9
        mov     r5, r5, lsr #16
        orr     lr, r5, lr, lsl #16
        sub     lr, lr, r12
        mov     lr, lr, asr #3
2:      ldmia   r2, {r7, r8}
        subs    r3, r3, #1
        stmia   r1!, {r7, r8, r12, lr}
        stmia   r2!, {r12, lr}
        bne     1b
        pop     {r4-r10, pc}
        .ltorg
        .size   gl_triangle_tiles, . - gl_triangle_tiles
        .section .note.GNU-stack, "", %progbits
