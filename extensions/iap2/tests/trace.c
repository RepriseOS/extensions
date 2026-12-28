// SPDX-License-Identifier: GPL-3.0-only
/* The trace keeps the first events and the newest, and stamps them with the
 * time of day. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rv_api.h"
#include "trace.h"

static uint32_t clock_now;

uint32_t Clock_GetMicroseconds(void)
{
    return clock_now;
}

uint32_t(rv_irq_save)(void)
{
    return 0;
}

void(rv_irq_restore)(uint32_t state)
{
    (void)state;
}

static int no_memory;

void *(rv_alloc)(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    return no_memory ? NULL : calloc(1, bytes);
}

void(rv_free)(rv_extension_handle self, void *block)
{
    (void)self;
    free(block);
}

/* 1 when the trace holds an event. */
static int holds_event(void)
{
    struct trace_entry e;
    uint32_t seq = trace_first();
    return trace_get(&seq, &e);
}

static void block(void)
{
    no_memory = 1;
    trace_open(NULL);
    trace_add(TRACE_ACTIVE, 1, NULL);
    trace_clear();
    assert(!holds_event() && !trace_take());
    no_memory = 0;
    trace_open(NULL);
    trace_add(TRACE_ACTIVE, 1, NULL);
    /* The next interface of the plug goes on with the block. */
    trace_open(NULL);
    assert(holds_event());
    free(trace_take());
    assert(!holds_event());
    trace_open(NULL);
    assert(!holds_event());
    printf("ok   without a block the events are left out\n");
}

static void keeps_head_and_tail(void)
{
    trace_clear();
    for (uint16_t i = 0; i < TRACE_HEAD + TRACE_TAIL + 100; i++)
        trace_add(TRACE_MESSAGE_RX, i, NULL);
    struct trace_entry e;
    uint32_t seq = trace_first();
    for (uint16_t i = 0; i < TRACE_HEAD; i++) {
        assert(trace_get(&seq, &e) && e.kind == TRACE_MESSAGE_RX && e.a == i);
    }
    assert(trace_get(&seq, &e) && e.kind == TRACE_SKIPPED && e.a == 100);
    for (uint16_t i = 0; i < TRACE_TAIL; i++) {
        assert(trace_get(&seq, &e) && e.kind == TRACE_MESSAGE_RX);
        assert(e.a == TRACE_HEAD + 100 + i);
    }
    assert(!trace_get(&seq, &e));

    /* A short plug has no gap. */
    trace_clear();
    trace_add(TRACE_ACTIVE, 1, NULL);
    seq = trace_first();
    assert(trace_get(&seq, &e) && e.kind == TRACE_ACTIVE);
    assert(!trace_get(&seq, &e));
    printf("ok   the first and the newest events stay\n");
}

static void time_of_day(void)
{
    trace_clear();
    clock_now = 5000u * 1000; /* 5 s on the trace clock */
    trace_add(TRACE_INACTIVE, 0, NULL);
    struct trace_entry e;
    uint32_t seq = trace_first();
    assert(trace_get(&seq, &e));
    char line[96];
    /* Read 2.5 s later, at 14:32:10 */
    trace_format(&e, line, sizeof line, 7500, (14 * 3600 + 32 * 60 + 10) * 1000u);
    assert(!strcmp(line, "14:32:07.500 USB inactive"));
    /* Across the trace clock's wrap and midnight. */
    e.ms = 4294967u - 1000;
    trace_format(&e, line, sizeof line, 500, 1000);
    assert(!strcmp(line, "23:59:59.500 USB inactive"));
    /* An event that came in after the clock was read. */
    e.ms = 520;
    trace_format(&e, line, sizeof line, 500, 1000);
    assert(!strcmp(line, "00:00:01.000 USB inactive"));
    printf("ok   events carry the time of day\n");
}

int main(void)
{
    block();
    keeps_head_and_tail();
    time_of_day();
    free(trace_take());
    printf("iAP2 trace tests passed\n");
    return 0;
}
