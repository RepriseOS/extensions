/* SPDX-License-Identifier: GPL-3.0-only */

/* The slot an effect's state lives in, and the buffer step around its take and
 * run. The pump task reads the state's pointer only while `busy` is set. Once Off
 * has faded out it posts `retire` to the UI task, which takes the pointer away
 * while `busy` is clear and frees the state. */

#include "../shared/output.h"
#include "rv_api.h"

enum { RETRY_MS = 1000 };

/* Off plays: no set waits and no fade lasts. */
static int idle(const struct dsp_effect_slot *slot,
                const struct dsp_effect_state *state)
{
    return !slot->on && !state->effect.fade.remaining &&
           !rv_handoff_pending(&state->effect.handoff);
}

/* UI task. */
static void retry(void *arg)
{
    struct dsp_effect_slot *slot = arg;
    slot->retry = NULL;
    slot->publish();
}

void dsp_effect_publish(struct dsp_effect_slot *slot, const void *set, int on)
{
    const struct dsp_effect *type = slot->type;
    struct dsp_effect_state *state = slot->state;
    if (!state && on && !(state = rv_alloc(slot->self, type->bytes))) {
        if (!slot->retry)
            slot->retry = rv_timer_start(slot->self, RETRY_MS, retry, slot);
        return;
    }
    rv_timer_stop(slot->self, &slot->retry);
    if (!state)
        return;
    /* The pump task sees `on` clear and the set pending, or neither. */
    uint32_t irq = rv_irq_save();
    memcpy((uint8_t *)state + type->next, set, type->set_bytes);
    state->effect.handoff.generation++;
    slot->on = (uint8_t)on;
    slot->state = state;
    rv_irq_restore(irq);
}

/* UI task. */
static void retire(void *arg)
{
    struct dsp_effect_slot *slot = arg;
    uint32_t irq = rv_irq_save();
    struct dsp_effect_state *state = slot->state;
    if (state && !slot->busy && idle(slot, state))
        slot->state = NULL;
    else
        state = NULL;
    rv_irq_restore(irq);
    if (state)
        rv_free(slot->self, state);
}

void dsp_effect_process(struct dsp_effect_slot *slot, int16_t *samples, uint32_t frames,
                        uint32_t rate)
{
    struct output_cursor *cursor = (struct output_cursor *)&slot->expected;
    slot->busy = 1;
    struct dsp_effect_state *state = slot->state;
    if (!state) {
        slot->busy = 0;
        output_expect(cursor, frames);
        slot->rate = rate;
        return;
    }
    const struct dsp_effect *type = slot->type;
    struct rv_effect *effect = &state->effect;
    uint8_t *base = (uint8_t *)state;
    effect->rate = slot->rate; /* a new state fades in at the rate that plays */
    output_begin(cursor, effect, &state->limiter, frames);
    int lead = type->waits_lead && effect->fade.remaining > RV_FADE_FRAMES;
    if ((rv_effect_pending(effect, rate) && !lead) || rate != effect->rate)
        type->take(state, rate);
    dsp_fade_run_limited(&effect->fade, &state->limiter, type->run,
                         base + type->playing, base + type->fading, samples, frames);
    int done = idle(slot, state);
    slot->rate = effect->rate;
    __asm__ volatile("" ::: "memory"); /* every access to the state comes before */
    slot->busy = 0;
    /* A post without room, or one that finds `busy` set, comes again with the
     * next buffer. */
    if (done)
        rv_ui_post(slot->self, retire, slot);
}
