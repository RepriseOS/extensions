/* SPDX-License-Identifier: GPL-3.0-only */

/* The core exports effect.c takes, for a host test: a call posted to the UI task
 * runs at once. `test_states` counts the states on the heap, `test_no_memory`
 * fails the next allocations. `test_tick` ends the timer an effect without
 * its state runs, and `test_timers` counts the running ones. */

#include "dsp.h"
#include <stdlib.h>

int test_states, test_no_memory, test_timers;

static void (*timer_callback)(void *arg);
static void *timer_arg;

void *(rv_alloc)(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    if (test_no_memory)
        return NULL;
    test_states++;
    return calloc(1, bytes);
}

void(rv_free)(rv_extension_handle self, void *block)
{
    (void)self;
    test_states -= block != NULL;
    free(block);
}

int(rv_ui_post)(rv_extension_handle self, void (*callback)(void *arg), void *arg)
{
    (void)self;
    callback(arg);
    return RV_OK;
}

struct rv_timer *(rv_timer_start)(rv_extension_handle self, uint32_t ms,
                                  void (*callback)(void *arg), void *arg)
{
    (void)self;
    if (!ms || test_timers)
        abort();
    test_timers++;
    timer_callback = callback;
    timer_arg = arg;
    return (struct rv_timer *)&timer_callback;
}

void(rv_timer_stop)(rv_extension_handle self, struct rv_timer **timer)
{
    (void)self;
    if (!*timer)
        return;
    if (*timer != (struct rv_timer *)&timer_callback || !test_timers)
        abort();
    *timer = NULL;
    test_timers--;
}

void test_tick(void)
{
    if (!test_timers)
        return;
    test_timers--;
    timer_callback(timer_arg);
}
