/* SPDX-License-Identifier: GPL-3.0-only */

/* The core exports the host tests give crossfeed.c: interrupt masking that counts. */

#include "crossfeed.h"
#include "rv_api.h"

static uint32_t irq_calls;

uint32_t rv_irq_save(void)
{
    irq_calls++;
    return 0;
}

void rv_irq_restore(uint32_t state)
{
    (void)state;
    irq_calls++;
}

uint32_t test_irq_calls(void)
{
    return irq_calls;
}

void crossfeed_process(int16_t *samples, uint32_t frames, uint32_t rate)
{
    dsp_effect_process(&crossfeed_slot, samples, frames, rate);
}
