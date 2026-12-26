// SPDX-License-Identifier: GPL-3.0-only
/* The trace keeps the first events and the newest, and stamps them with the
 * time of day. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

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
    keeps_head_and_tail();
    time_of_day();
    printf("iAP2 trace tests passed\n");
    return 0;
}
