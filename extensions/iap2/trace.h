/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_TRACE_H
#define IAP2_TRACE_H

#include <stddef.h>
#include <stdint.h>
#include "rv_api.h"

/* The events of the current plug in RAM, for the log. The accessory task
 * adds them; the UI task writes them out. The first TRACE_HEAD events stay;
 * after them a ring keeps the newest. */

enum trace_kind {
    TRACE_ACTIVE,   /* a: 1 at high speed */
    TRACE_INACTIVE,
    TRACE_DETECT,   /* a: 1 answered, 0 left for iAP1 */
    TRACE_RX,       /* a: packet bytes; data: control, seq, ack, session */
    TRACE_TX,       /* the same for a packet the iPod sends */
    TRACE_MESSAGE_RX, /* a: control message id */
    TRACE_MESSAGE_TX,
    TRACE_BAD,      /* a: bytes of a claimed message the link rejected; data: its first bytes */
    TRACE_ROUTE,    /* a: enum route, the protocol the connection runs */
    TRACE_STALL,    /* a: enum route_why, why iAP2 stalled; data: 1 when USB
                    * reconnects for iAP2 again */
    TRACE_FAILED,   /* a: enum route_why */
    TRACE_SKIPPED,  /* a: events the ring dropped between the first and the newest */
};

enum { TRACE_HEAD = 192, TRACE_TAIL = 320 };

struct trace_entry {
    uint32_t ms;
    uint8_t kind;
    uint8_t data[4];
    uint8_t reserved;
    uint16_t a;
};

/* The block for the events, unless there is one. Without memory the events are
 * left out. Any task that may use the heap. */
void trace_open(rv_extension_handle self);
/* UI task: ends the trace. The caller frees the block with rv_free. */
void *trace_take(void);

void trace_clear(void);
/* An event, stamped with the microsecond clock. */
void trace_add(enum trace_kind kind, uint16_t a, const uint8_t *data);

/* The control messages in a payload of the control session. */
void trace_messages(enum trace_kind kind, const uint8_t *payload, size_t bytes);

/* Reading: start at trace_first; trace_get takes entry *seq and moves *seq
 * on. Past dropped entries it gives one TRACE_SKIPPED entry. 0 past the
 * newest. */
uint32_t trace_first(void);
int trace_get(uint32_t *seq, struct trace_entry *entry);

/* The time of day of `ms` on the trace clock, as 14:32:07.500. `now_ms` is
 * the trace clock and `now_day_ms` the time of day, both read at the same
 * moment. */
void trace_stamp(uint32_t ms, char *out, uint32_t capacity, uint32_t now_ms, uint32_t now_day_ms);

/* One entry as text after its trace_stamp. */
void trace_format(const struct trace_entry *entry, char *out, uint32_t capacity, uint32_t now_ms,
                  uint32_t now_day_ms);

#endif
