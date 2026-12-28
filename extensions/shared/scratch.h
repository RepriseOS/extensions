/* SPDX-License-Identifier: GPL-3.0-only */

/* Memory that only a draw works in. It is taken in the draw and goes once no draw has
 * asked for it for a while. The next draw then gets a block without content. UI task. */

#ifndef SCRATCH_H
#define SCRATCH_H
#include "rv_api.h"
#include "rv_ui.h"
#include <stddef.h>
#include <stdint.h>

extern rv_extension_handle self;

struct scratch {
    void *block;
    struct rv_timer *timer;
    int used; /* since the timer started */
};

static void scratch_drop(struct scratch *s)
{
    rv_timer_cancel(self, &s->timer);
    if (s->block)
        rv_free(self, s->block);
    s->block = NULL;
}

static void scratch_idle(void *arg)
{
    enum { IDLE_MS = 4000 };

    struct scratch *s = arg;
    s->timer = NULL;
    if (!s->used) {
        scratch_drop(s);
        return;
    }
    s->used = 0;
    /* Without a timer the block stays until a draw starts one. */
    s->timer = rv_timer_start(self, IDLE_MS, 0, scratch_idle, s);
}

/* The block, of `bytes` in every call; NULL without memory. */
static inline void *scratch_take(struct scratch *s, uint32_t bytes)
{
    s->used = 1;
    if (!s->block)
        s->block = rv_alloc(self, bytes);
    if (s->block && !s->timer)
        scratch_idle(s);
    return s->block;
}

#endif
