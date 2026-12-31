/* SPDX-License-Identifier: GPL-3.0-only */

/* shared/bank.c as the tests drive it: one bank over the rv_api interrupt
 * masking that counts, built once for each BANK_STAGES the effects use. */

#include "bank.h"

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

static struct bank_set setting; /* what the effect's settings ask for */
static void publish(void);
static struct dsp_effect_slot slot = {.type = &bank_effect, .publish = publish};

static void publish(void)
{
    bank_publish(&slot, &setting);
}

void test_publish(const struct bank_set *set)
{
    setting = *set;
    publish();
}

void test_process(int16_t *samples, uint32_t frames, uint32_t rate)
{
    dsp_effect_process(&slot, samples, frames, rate);
}
