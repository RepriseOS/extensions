/* SPDX-License-Identifier: GPL-3.0-only */

/* The inner loops of glass.c, which has the same in C for the tests on a computer.
 *
 * First a row, and two columns, of an RGB565 picture through two running means: one of
 * `length` pixels and one of 4 of its sums. The order of the two makes no difference.
 *
 * A pixel with its green moved up by 16 has room above each channel, so one addition
 * adds all three. `two` is the sum of the last four first sums, which stay in o0 to o3:
 * a step replaces the oldest one. The buffer holds the pixels until they leave the first
 * sum. `two` starts with the half that rounds. */

    .syntax unified
    .arch armv5te
    .arm
    .text

two     .req r4
o0      .req r5
o1      .req r6
o2      .req r7
o3      .req r8
in      .req r9
was     .req r10
buffer  .req r11
channels .req lr

/* Pixel `k` of those before the first result: `load` gets `in`, and `was` from the
 * length on. The new first sum takes the place of `old`; `last` is the one before. */
    .macro  begin_pixel load, length, k, old, last
    .if     \k >= \length
    ldr     was, [buffer, #-4 * \length]
    .endif
    \load
    .if     \k >= 4
    sub     two, two, \old
    .endif
    .if     \k
    add     \old, \last, in
    .else
    mov     \old, in
    .endif
    .if     \k >= \length
    sub     \old, \old, was
    .endif
    add     two, two, \old
    .endm

    .macro  begin load, length, shift
    ldr     two, =(0x00200801 << (\shift - 1))
    begin_pixel \load, \length, 0, o0, o3
    begin_pixel \load, \length, 1, o1, o0
    begin_pixel \load, \length, 2, o2, o1
    begin_pixel \load, \length, 3, o3, o2
    .if     \length >= 4
    begin_pixel \load, \length, 4, o0, o3
    begin_pixel \load, \length, 5, o1, o0
    .endif
    .if     \length == 8
    begin_pixel \load, \length, 6, o2, o1
    begin_pixel \load, \length, 7, o3, o2
    begin_pixel \load, \length, 8, o0, o3
    begin_pixel \load, \length, 9, o1, o0
    .endif
    .endm

/* `count` times `step`, four at a time; `a` is the oldest sum and `d` the last one. */
    .macro  repeat_from step, count, length, shift, a, b, c, d
    subs    \count, \count, #4
    blt     2f
1:  \step  \length, \shift, \a, \d
    \step  \length, \shift, \b, \a
    \step  \length, \shift, \c, \b
    \step  \length, \shift, \d, \c
    subs    \count, \count, #4
    bge     1b
2:  adds    \count, \count, #4
    beq     3f
    \step  \length, \shift, \a, \d
    subs    \count, \count, #1
    beq     3f
    \step  \length, \shift, \b, \a
    subs    \count, \count, #1
    beq     3f
    \step  \length, \shift, \c, \b
3:
    .endm

    .macro  repeat step, count, length, shift
    .if     \length == 2           @ four pixels came before, otherwise 6 or 10
    repeat_from \step, \count, \length, \shift, o0, o1, o2, o3
    .else
    repeat_from \step, \count, \length, \shift, o2, o3, o0, o1
    .endif
    .endm

    .macro  row_load
    ldrh    in, [r1], #2
    orr     in, in, in, lsl #16
    and     in, channels, in
    str     in, [buffer], #4
    .endm

    .macro  row_step length, shift, old, last
    ldrh    in, [r1], #2
    ldr     was, [buffer, #-4 * \length]
    sub     two, two, \old
    orr     in, in, in, lsl #16
    and     in, channels, in
    str     in, [buffer], #4
    add     \old, \last, in
    sub     \old, \old, was
    add     two, two, \old
    and     r12, channels, two, lsr #\shift
    orr     r12, r12, r12, lsr #16
    strh    r12, [r0], #2
    .endm

/* A word has two pixels. Masked, it is red and blue of the first with green of the
 * second, with the same room above each. Turned by 16, it is the rest. The first pass
 * leaves its result in the buffer in place of the pixels that left the sum. */
    .macro  first_load
    ldr     in, [r1], r12
    and     in, channels, in
    str     in, [buffer], #4
    .endm

    .macro  first_step length, shift, old, last
    ldr     in, [r1], r12
    ldr     was, [buffer, #-4 * \length]
    sub     two, two, \old
    and     in, channels, in
    str     in, [buffer], #4
    add     \old, \last, in
    sub     \old, \old, was
    add     two, two, \old
    and     in, channels, two, lsr #\shift
    str     in, [buffer, #-4 - 4 * \length]
    .endm

    .macro  second_load
    ldr     in, [r1], r12
    and     in, channels, in, ror #16
    str     in, [buffer], #4
    .endm

/* The result of the first pass for this step is 4 * COLUMN bytes before the buffer. */
    .equ    COLUMN, 88
    .macro  second_step length, shift, old, last
    ldr     in, [r1], r12
    ldr     was, [buffer, #-4 * \length]
    sub     two, two, \old
    and     in, channels, in, ror #16
    str     in, [buffer], #4
    add     \old, \last, in
    ldr     in, [buffer, #-4 - 4 * \length - 4 * COLUMN]
    sub     \old, \old, was
    add     two, two, \old
    and     was, channels, two, lsr #\shift
    orr     in, in, was, ror #16
    str     in, [r0], r2
    .endm

/* For each softness:
 * void glass_soften_row<softness>(uint16_t *to, const uint16_t *from, int count,
 *                                 uint32_t *buffer)
 * void glass_soften_columns<softness>(uint32_t *to, const uint32_t *from, int stride,
 *                                     int count, uint32_t *buffer, int from_stride) */
    .macro  soften softness, length, shift
    .global glass_soften_row\softness
    .type   glass_soften_row\softness, %function
glass_soften_row\softness:
    push    {r4-r11, lr}
    ldr     channels, =0x07e0f81f
    mov     buffer, r3
    begin   row_load, \length, \shift
    repeat  row_step, r2, \length, \shift
    pop     {r4-r11, pc}
    .size   glass_soften_row\softness, . - glass_soften_row\softness

    .global glass_soften_columns\softness
    .type   glass_soften_columns\softness, %function
glass_soften_columns\softness:
    push    {r1, r3, r4-r11, lr}
    ldr     buffer, [sp, #44]
    ldr     r12, [sp, #48]
    ldr     channels, =0x07e0f81f
    begin   first_load, \length, \shift
    repeat  first_step, r3, \length, \shift
    ldr     r1, [sp]
    ldr     r3, [sp, #4]
    ldr     buffer, [sp, #44]
    add     buffer, buffer, #4 * COLUMN
    begin   second_load, \length, \shift
    repeat  second_step, r3, \length, \shift
    add     sp, sp, #8
    pop     {r4-r11, pc}
    .size   glass_soften_columns\softness, . - glass_soften_columns\softness
    .ltorg
    .endm

    soften  1, 2, 3
    soften  2, 4, 4
    soften  3, 8, 5

    .unreq  two
    .unreq  o0
    .unreq  o1
    .unreq  o2
    .unreq  o3
    .unreq  in
    .unreq  was
    .unreq  buffer
    .unreq  channels

    .equ    ROW, 704            /* from a cell to the one below it */

/* void glass_line(uint32_t *to, const struct glass_cell *cell, int count, uint32_t v,
 *                 uint32_t stays, uint32_t add_pair, uint32_t add_green, uint32_t by,
 *                 const struct glass_cell *around)
 *
 * make_line() of glass.c. */
    .macro  line_cell with_around
    ldmia   r1!, {r8, r9}
    ldr     r10, [r1, #ROW - 8]
    ldr     r11, [r1, #ROW - 4]
    sub     r10, r10, r8
    mov     r8, r8, lsl #4
    sub     r11, r11, r9
    mov     r9, r9, lsl #4
    mla     r8, r3, r10, r8
    smlabb  r9, r11, r3, r9
    and     r8, r7, r8, lsr #4
    mov     r9, r9, lsr #4
    mla     r8, r4, r8, r5
    smlabb  r9, r9, r4, r6
    .if \with_around
    ldmia   lr!, {r10, r11}
    mla     r8, r12, r10, r8
    smlabb  r9, r11, r12, r9
    .endif
    and     r8, r7, r8, lsr #6
    mov     r9, r9, lsr #6
    mov     r10, r8, lsr #16
    add     r8, r8, r10, lsl #11
    sub     r8, r8, r10, lsl #16
    orr     r8, r8, r9, lsl #21
    str     r8, [r0], #4
    .endm

    .global glass_line
    .type   glass_line, %function
glass_line:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    add     r12, sp, #36
    ldmia   r12, {r4, r5, r6, r12, lr}
    ldr     r7, =0x03ff03ff
    cmp     r12, #0
    bne     2f
1:  line_cell 0
    subs    r2, r2, #1
    bgt     1b
    pop     {r4-r11, pc}
2:  line_cell 1
    subs    r2, r2, #1
    bgt     2b
    pop     {r4-r11, pc}
    .size   glass_line, . - glass_line

/* void glass_ring(uint16_t *to, const struct glass_mix *mix, int step_count,
 *                 const struct glass_cell *cells, int x, int y, int sign_x, int sign_y,
 *                 int shift, const struct glass_cell *around, uint32_t high,
 *                 uint32_t low, uint32_t tint_pair, uint32_t tint_green,
 *                 uint32_t dots[4] on the stack)
 *
 * The pixels of color_ring() of glass.c before what is outside shows through. Bytes from
 * one mix to the next are in the upper half of step_count. The two shifts of an edge
 * lie `shift` bytes from its mix. dots[] goes by the address of a pixel.
 *
 * r2 and r3 are red and blue of the blurred picture and of the colours around, r4 is
 * the green of both, the latter in the upper half. */
    .equ    CELLS, 0
    .equ    X, 40
    .equ    AROUND, 60
    .equ    HIGH, 64
    .equ    TINT, 72
    .equ    DOTS, 80

    .macro  ring_pixel
    ldrh    r8, [r0]
    ldrb    r9, [r1]                @ stays
    ldrb    r10, [r1, #3]           @ around
    orr     r8, r8, r8, lsl #16
    and     r8, r6, r8
    mul     r11, r2, r9
    smulbb  r12, r4, r9
    ldrb    r9, [r1, #2]            @ white
    mla     r11, r3, r10, r11
    smlatb  r12, r4, r10, r12
    ldrb    r10, [r1, #4]           @ tint
    rsb     lr, r9, r9, lsl #5
    add     r11, r11, lr, lsl #5
    add     r11, r11, lr, lsl #21
    rsb     lr, r9, r9, lsl #6
    ldr     r9, [sp, #TINT]
    add     r12, r12, lr, lsl #5
    ldr     lr, [sp, #TINT + 4]
    mla     r11, r9, r10, r11
    ldrb    r9, [r1, #1]            @ clear
    mla     r12, lr, r10, r12
    and     r11, r5, r11, lsr #6
    and     r10, r0, #6
    mov     lr, r11, lsr #16
    add     r11, r11, lr, lsl #11
    sub     r11, r11, lr, lsl #16
    add     r10, sp, r10, lsl #1
    ldr     r10, [r10, #DOTS]
    mov     r12, r12, lsr #6
    orr     r11, r11, r12, lsl #21
    mla     r11, r8, r9, r11
    add     r1, r1, r7, asr #16
    add     r11, r11, r10
    and     r11, r6, r11, lsr #5
    orr     r11, r11, r11, lsr #16
    strh    r11, [r0], #2
    .endm

    .global glass_ring
    .type   glass_ring, %function
glass_ring:
    movs    r12, r2, lsl #16
    bxeq    lr
    push    {r3-r11, lr}
    ldr     r5, =0x03ff03ff
    ldr     r6, =0x07e0f81f
    mov     r7, r2
1:  add     r12, sp, #X
    ldmia   r12, {r2, r3, r4, r8, r9}   @ x, y, their signs, shift
    ldrsb   r10, [r1, r9]
    add     r9, r9, #1
    ldrsb   r11, [r1, r9]
    smlabb  r10, r10, r4, r2
    smlabb  r11, r11, r8, r3
    ldr     r8, [sp, #CELLS]
    add     lr, r2, #8
    str     lr, [sp, #X]
    mov     r3, r11, asr #4
    mov     r4, #ROW
    smlabb  r8, r3, r4, r8
    mov     r3, r10, asr #4
    add     r8, r8, r3, lsl #3          @ the upper left one of four cells
    mov     r10, r10, lsr #1
    and     r10, r10, #7
    mov     r11, r11, lsr #1
    and     r11, r11, #7
    smulbb  r12, r10, r11               @ parts of 64: lower right,
    mov     r10, r10, lsl #3
    rsb     r11, r12, r11, lsl #3       @ lower left,
    rsb     r9, r10, #64
    sub     r9, r9, r11                 @ upper left,
    sub     r10, r10, r12               @ upper right
    str     r12, [sp, #-8]!
    str     r11, [sp, #4]
    ldmia   r8, {r2, r3, r4, r11}
    mul     r12, r2, r9
    smulbb  r3, r3, r9
    mla     r12, r4, r10, r12
    smlabb  r3, r11, r10, r3
    add     r8, r8, #ROW
    ldmia   sp!, {r9, r10}
    ldmia   r8, {r2, r4, r8, r11}
    mla     r12, r2, r10, r12
    smlabb  r3, r4, r10, r3
    mla     r2, r8, r9, r12
    smlabb  r4, r11, r9, r3
    and     r2, r5, r2, lsr #6
    mov     r4, r4, lsr #6
    add     r12, sp, #AROUND
    ldmia   r12, {r8, r9, r10}          @ around, high, low
    mov     lr, lr, asr #4
    add     r8, r8, lr, lsl #3
    ldmia   r8, {r11, r12}
    ldr     lr, [r8, #ROW]
    ldr     r8, [r8, #ROW + 4]
    mul     r3, r11, r9
    smulbb  r12, r12, r9
    mla     r3, lr, r10, r3
    smlabb  r12, r8, r10, r12
    and     r3, r5, r3, lsr #3
    mov     r12, r12, lsr #3
    orr     r4, r4, r12, lsl #16
    ring_pixel
    sub     r7, r7, #1
    movs    r8, r7, lsl #16
    beq     2f
    ring_pixel
    sub     r7, r7, #1
    movs    r8, r7, lsl #16
    bne     1b
2:  pop     {r3-r11, pc}
    .size   glass_ring, . - glass_ring

/* void glass_copy_words(uint32_t *to, const uint32_t *from, int count) */
    .global glass_copy_words
    .type   glass_copy_words, %function
glass_copy_words:
    push    {r4-r10, lr}
    subs    r2, r2, #8
    blt     2f
1:  ldmia   r1!, {r3-r10}
    subs    r2, r2, #8
    stmia   r0!, {r3-r10}
    bge     1b
2:  adds    r2, r2, #8
    pople   {r4-r10, pc}
3:  ldr     r3, [r1], #4
    subs    r2, r2, #1
    str     r3, [r0], #4
    bgt     3b
    pop     {r4-r10, pc}
    .size   glass_copy_words, . - glass_copy_words

/* void glass_take_pairs(uint32_t *to, const uint32_t *from, int pairs): pixels of a
 * 32-bit layer as RGB565. */
    .global glass_take_pairs
    .type   glass_take_pairs, %function
glass_take_pairs:
    push    {r4, r5, lr}
1:  ldmia   r1!, {r3, r4}
    subs    r2, r2, #1
    and     r5, r3, #0xf80000
    mov     r12, r5, lsr #8
    and     r5, r3, #0xfc00
    orr     r12, r12, r5, lsr #5
    and     r5, r3, #0xf8
    orr     r12, r12, r5, lsr #3
    and     r5, r4, #0xf80000
    orr     r12, r12, r5, lsl #8
    and     r5, r4, #0xfc00
    orr     r12, r12, r5, lsl #11
    and     r5, r4, #0xf8
    orr     r12, r12, r5, lsl #13
    str     r12, [r0], #4
    bgt     1b
    pop     {r4, r5, pc}
    .size   glass_take_pairs, . - glass_take_pairs
    .ltorg
