/* SPDX-License-Identifier: GPL-3.0-only */
.syntax unified
.arm
.text
.align 2
.global dsp_cascade_channel
.type dsp_cascade_channel, %function
/* r0 stage, r1 first interleaved sample, r2 nonzero frames, r3 channel.
 * Keep all five coefficients and both pairs of history samples in registers. */
dsp_cascade_channel:
    push    {r4-r11, lr}
    add     ip, r0, #52
    add     ip, ip, r3, lsl #2
    add     lr, r0, #20
    add     lr, lr, r3, lsl #4
    push    {ip, lr}
    ldm     lr, {r7-r10}            @ x1, x2, y1, y2
    ldr     r11, [ip]               @ 24-bit error
    mov     lr, r0
    mov     r0, r1
    mov     r1, r2
    ldm     lr, {r2-r6}             @ b0, b1, b2, a1, a2
    /* Alternate the histories: the old x2 and y2 become the new x and y. */
.macro sample x1, x2, y1, y2
    mov     ip, #0
    smlal   r11, ip, \x2, r4
    ldr     \x2, [r0]
    smlal   r11, ip, \x1, r3
    smlal   r11, ip, \x2, r2
    smlal   r11, ip, \y1, r5
    smlal   r11, ip, \y2, r6
    mov     \y2, ip, lsl #8
    cmp     ip, \y2, asr #8
    orr     \y2, \y2, r11, lsr #24
    bic     r11, r11, #0xff000000
    bne     .Lclip\@
.Lstore\@:
    str     \y2, [r0], #8
    .subsection 1
.Lclip\@:
    mvn     \y2, #0x80000000
    eor     \y2, \y2, ip, asr #31
    mov     r11, #0x800000
    b       .Lstore\@
    .previous
.endm
    tst     r1, #1
    beq     2f
    sample  r7, r8, r9, r10
    subs    r1, r1, #1
    /* Put the histories in their even-frame registers. */
    mov     lr, r7
    mov     r7, r8
    mov     r8, lr
    mov     lr, r9
    mov     r9, r10
    mov     r10, lr
    beq     3f
2:
    sample  r7, r8, r9, r10
    sample  r8, r7, r10, r9
    subs    r1, r1, #2
    bne     2b
3:
    pop     {ip, lr}
    stm     lr, {r7-r10}
    str     r11, [ip]
    pop     {r4-r11, pc}
.size dsp_cascade_channel, .-dsp_cascade_channel

/* r0 S16 frames, r1 samples with nine fraction bits, r2 nonzero frames. */
.global dsp_cascade_widen
.type dsp_cascade_widen, %function
dsp_cascade_widen:
    push    {r4, r5, lr}
    tst     r2, #1
    beq     2f
    ldrsh   r3, [r0], #2
    ldrsh   r4, [r0], #2
    mov     r3, r3, lsl #9
    mov     r4, r4, lsl #9
    stm     r1!, {r3, r4}
    subs    r2, r2, #1
    popeq   {r4, r5, pc}
2:
    ldrsh   r3, [r0], #2
    ldrsh   r4, [r0], #2
    ldrsh   r5, [r0], #2
    ldrsh   ip, [r0], #2
    mov     r3, r3, lsl #9
    mov     r4, r4, lsl #9
    mov     r5, r5, lsl #9
    mov     ip, ip, lsl #9
    stm     r1!, {r3, r4, r5, ip}
    subs    r2, r2, #2
    bne     2b
    pop     {r4, r5, pc}
.size dsp_cascade_widen, .-dsp_cascade_widen

/* r0 samples with nine fraction bits, r1 nonzero frames: rounded to the S16
 * scale in place. The shift leaves the bit below the result in the carry. */
.global dsp_cascade_narrow
.type dsp_cascade_narrow, %function
dsp_cascade_narrow:
    push    {r4, lr}
.macro narrow r
    movs    \r, \r, asr #9
    adc     \r, \r, #0
.endm
    tst     r1, #1
    beq     2f
    ldm     r0, {r2, r3}
    narrow  r2
    narrow  r3
    stm     r0!, {r2, r3}
    subs    r1, r1, #1
    popeq   {r4, pc}
2:
    ldm     r0, {r2, r3, r4, ip}
    narrow  r2
    narrow  r3
    narrow  r4
    narrow  ip
    stm     r0!, {r2, r3, r4, ip}
    subs    r1, r1, #2
    bne     2b
    pop     {r4, pc}
.size dsp_cascade_narrow, .-dsp_cascade_narrow

/* r0 wide frames, r1 the delay line at its next frame, r2 S16 output, r3
 * frames, at least one and no more than the line holds from there. Stores
 * each frame in the line and plays the one it replaces, up to a sample
 * outside +-32767. Returns the frames left. */
.global dsp_limiter_pass
.type dsp_limiter_pass, %function
dsp_limiter_pass:
    push    {r4-r7, lr}
    mov     ip, #0x8000
    sub     ip, ip, #1
    add     lr, ip, #0x8000
1:
    ldm     r0!, {r4, r5}
    add     r6, r4, ip
    add     r7, r5, ip
    cmp     r6, lr
    cmplo   r7, lr
    bhs     2f
    ldm     r1, {r6, r7}
    stm     r1!, {r4, r5}
    strh    r6, [r2], #2
    strh    r7, [r2], #2
    subs    r3, r3, #1
    bne     1b
2:
    mov     r0, r3
    pop     {r4-r7, pc}
.size dsp_limiter_pass, .-dsp_limiter_pass

/* The same with a cut below unity gain and no sample over full scale left in
 * the line: the cut shrinks by a 4096th of itself and one more each frame, and
 * the gain, Q12, scales the frame that plays. The fifth argument points at the
 * cut, above 0. Ends once the cut is 0. */
.global dsp_limiter_release
.type dsp_limiter_release, %function
dsp_limiter_release:
    push    {r4-r11, lr}
    ldr     r11, [sp, #36]
    ldr     r8, [r11]
    mov     ip, #0x8000
    sub     ip, ip, #1
    add     lr, ip, #0x8000
    mov     r10, #0x800
1:
    ldm     r0!, {r4, r5}
    add     r6, r4, ip
    add     r7, r5, ip
    cmp     r6, lr
    cmplo   r7, lr
    bhs     2f
    ldm     r1, {r6, r7}
    stm     r1!, {r4, r5}
    sub     r8, r8, r8, asr #12
    subs    r8, r8, #1
    movmi   r8, #0
    rsb     r9, r8, #0x40000000
    mov     r9, r9, asr #18
    mla     r4, r6, r9, r10
    mla     r5, r7, r9, r10
    mov     r4, r4, asr #12
    mov     r5, r5, asr #12
    strh    r4, [r2], #2
    strh    r5, [r2], #2
    subs    r3, r3, #1
    cmpne   r8, #0
    bne     1b
2:
    str     r8, [r11]
    mov     r0, r3
    pop     {r4-r11, pc}
.size dsp_limiter_release, .-dsp_limiter_release
