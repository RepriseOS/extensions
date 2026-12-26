/* SPDX-License-Identifier: GPL-3.0-only */

#include "osos-2.0.5.h"

/* Mixes one sound effect into a block of 16-bit stereo. Apple has a function
 * per sample format. The four here are for a source whose rate differs from
 * the output's. They take the arguments of Apple's functions and leave the
 * same output and the same voice.
 *
 * void voice_mix_*(voice, out, mix, samples, frames)
 *   out, mix: 16-bit stereo; out is mix with the sound added, clipped
 *   samples:  the source, with the frame after the last one, for the filter
 *   frames:   in: frames to mix, out: frames mixed, fewer at the source's end
 *
 * Two equal gains of 0x7fff and more count as full, as in Apple's functions. A
 * block that is not word aligned, that would step past 65,535 source frames or
 * that has any other gain above full goes to Apple's function. The position is
 * stored once per block. */

        .syntax unified
        .arch   armv5te
        .arm
        .text

place   .req r0         /* source position in the block, 16.16 */
out     .req r1
mix     .req r2
samples .req r3
step    .req r4
count   .req r5         /* frames left */
limit   .req r6         /* the source ends once place reaches it */
gain_l  .req r7         /* 0x8000 is full */
gain_r  .req r8
t0      .req r9
t1      .req r10
t2      .req r11
t3      .req r12
t4      .req lr

        .equ    VOICE, 0
        .equ    FRAMES, 40

        /* value = from + (to - from) * fraction, Q15 */
        .macro  filter from, to, fraction
        sub     \to, \to, \from
        mul     \to, \fraction, \to
        add     \from, \from, \to, asr #15
        .endm

        .macro  fraction out_
        mov     \out_, place, lsl #16
        mov     \out_, \out_, lsr #17
        .endm

        /* Adds the products left and right, Q15, to a frame of the mix. */
        .macro  add_frame left, right, t, w
        ldr     \w, [mix], #4
        mov     \t, \w, lsl #16
        sub     \w, \w, \t, lsr #16
        qdadd   \t, \t, \left
        qdadd   \w, \w, \right
        mov     \w, \w, lsr #16
        mov     \t, \t, lsr #16
        orr     \t, \t, \w, lsl #16
        str     \t, [out], #4
        .endm

        .macro  next_frame loop
        add     place, place, step
        cmp     place, limit
        bhs     source_end
        subs    count, count, #1
        bne     \loop
        b       block_end
        .endm

        .macro  mixer name, original
        .global \name
        .type   \name, %function
\name:
        push    {r0, r4-r11, lr}
        bl      begin
        .word   \original
        .endm

        mixer   voice_mix_mono16, ADDR_AudioVoice_MixMono16Resampled
1:      mov     t1, place, lsr #16
        add     t1, samples, t1, lsl #1
        ldrsh   t0, [t1]
        ldrsh   t1, [t1, #2]
        fraction t2
        filter  t0, t1, t2
        mul     t3, gain_r, t0
        mul     t0, gain_l, t0
        add_frame t0, t3, t1, t2
        next_frame 1b

        mixer   voice_mix_mono8, ADDR_AudioVoice_MixMono8Resampled
1:      add     t1, samples, place, lsr #16
        ldrsb   t0, [t1]
        ldrsb   t1, [t1, #1]
        fraction t2
        sub     t1, t1, t0
        mul     t1, t2, t1
        mov     t0, t0, lsl #8
        add     t0, t0, t1, asr #7
        mul     t3, gain_r, t0
        mul     t0, gain_l, t0
        add_frame t0, t3, t1, t2
        next_frame 1b

        mixer   voice_mix_stereo16, ADDR_AudioVoice_MixStereo16Resampled
1:      mov     t3, place, lsr #16
        add     t3, samples, t3, lsl #2
        ldrsh   t0, [t3]
        ldrsh   t1, [t3, #4]
        ldrsh   t2, [t3, #2]
        ldrsh   t3, [t3, #6]
        fraction t4
        filter  t0, t1, t4
        filter  t2, t3, t4
        mul     t0, gain_l, t0
        mul     t2, gain_r, t2
        add_frame t0, t2, t1, t3
        next_frame 1b

        mixer   voice_mix_stereo8, ADDR_AudioVoice_MixStereo8Resampled
1:      mov     t3, place, lsr #16
        add     t3, samples, t3, lsl #1
        ldrsb   t0, [t3]
        ldrsb   t1, [t3, #2]
        ldrsb   t2, [t3, #1]
        ldrsb   t3, [t3, #3]
        mov     t0, t0, lsl #8
        mov     t1, t1, lsl #8
        mov     t2, t2, lsl #8
        mov     t3, t3, lsl #8
        fraction t4
        filter  t0, t1, t4
        filter  t2, t3, t4
        mul     t0, gain_l, t0
        mul     t2, gain_r, t2
        add_frame t0, t2, t1, t3
        next_frame 1b

/* Loads the registers from the voice and returns past the word after the
 * call. That word is Apple's function. */
begin:  ldr     r12, [sp, #FRAMES]
        ldr     count, [r12]
        ldr     step, [r0, #AudioVoice_step]
        ldr     r9, [r0, #AudioVoice_fraction]
        orr     r12, out, mix
        tst     r12, #3
        bne     original
        mov     r10, r9
        mov     r11, #0
        umlal   r10, r11, step, count
        cmp     r11, #0
        cmneq   r10, #1
        bne     1f
original:
        ldr     r12, [lr]
        pop     {r0, r4-r11, lr}
        bx      r12
1:      cmp     r11, #0
        bne     original

        ldr     r10, [r0, #AudioVoice_plays_left]
        ldr     r11, [r0, #AudioVoice_source_frame_count]
        ldr     r12, [r0, #AudioVoice_source_frame]
        mvn     limit, #0
        cmp     r10, #1
        beq     1f
        sub     r11, r11, r12
        add     r11, r11, r9, lsr #16
        subs    r11, r11, #1
        movle   limit, #0
        ble     1f
        cmp     r11, #0x10000
        movlt   limit, r11, lsl #16
1:      ldr     gain_l, [r0, #AudioVoice_left_gain]
        ldr     gain_r, [r0, #AudioVoice_right_gain]
        cmp     gain_l, gain_r
        bne     1f
        mov     r10, #0x8000
        sub     r11, r10, #1
        cmp     gain_l, r11
        movge   gain_l, r10
        movge   gain_r, r10
1:      cmp     gain_l, #0x8000
        cmpls   gain_r, #0x8000
        bhi     original
        mov     place, r9
        cmp     count, #0
        addne   pc, lr, #4
        b       block_end

source_end:
        ldr     r9, [sp, #VOICE]
        mov     r10, #1
        strb    r10, [r9, #AudioVoice_source_ended]
        sub     count, count, #1
        sub     r12, place, step        /* the last frame mixed */
        b       1f
block_end:
        ldr     r9, [sp, #VOICE]
        mov     r12, place
1:      ldr     r10, [r9, #AudioVoice_fraction]
        ldr     r11, [r9, #AudioVoice_source_frame]
        mov     r12, r12, lsl #16
        add     r11, r11, place, lsr #16
        sub     r11, r11, r10, lsr #16
        mov     r12, r12, lsr #16
        str     r11, [r9, #AudioVoice_source_frame]
        str     r12, [r9, #AudioVoice_fraction]
        ldr     r12, [sp, #FRAMES]
        ldr     r10, [r12]
        sub     r10, r10, count
        str     r10, [r12]
        pop     {r0, r4-r11, pc}
        .section .note.GNU-stack, "", %progbits
