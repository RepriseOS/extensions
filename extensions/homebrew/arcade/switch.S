/* SPDX-License-Identifier: GPL-3.0-only */

/* void arcade_switch(void **save, void *const *resume): leaves the stack at
 * *save and goes on where *resume was left. Ten words keep sp a multiple of
 * eight. */
    .arm
    .text
    .align 2
    .global arcade_switch
    .type arcade_switch, %function
arcade_switch:
    push {r3-r11, lr}
    str sp, [r0]
    ldr sp, [r1]
    pop {r3-r11, pc}
    .size arcade_switch, . - arcade_switch
