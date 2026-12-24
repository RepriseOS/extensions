/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_TRACE_H
#define IAP2_TRACE_H

#include <stddef.h>
#include <stdint.h>

/* The events of the current connection in RAM, for the log of a failed
 * connection. The accessory task adds them; the UI task writes them out.
 * The oldest go when the ring is full. */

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
    TRACE_STALL,    /* a: enum route_why, why iAP2 stalled */
    TRACE_FAILED,   /* a: enum route_why */
};

struct trace_entry {
    uint32_t ms;
    uint8_t kind;
    uint8_t data[4];
    uint8_t reserved;
    uint16_t a;
};

void trace_clear(void);
/* An event, stamped with the microsecond clock. */
void trace_add(enum trace_kind kind, uint16_t a, const uint8_t *data);

/* The control messages in a payload of the control session. */
void trace_messages(enum trace_kind kind, const uint8_t *payload, size_t bytes);

/* Reading: start at trace_first; trace_get takes entry *seq and moves *seq
 * on, past entries the ring dropped meanwhile; 0 past the newest. */
uint32_t trace_first(void);
int trace_get(uint32_t *seq, struct trace_entry *entry);

/* One entry as text. */
void trace_format(const struct trace_entry *entry, char *out, uint32_t capacity);

#endif
