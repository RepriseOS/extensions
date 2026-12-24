/* SPDX-License-Identifier: GPL-3.0-only */
#include "trace.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "route.h"

enum { ENTRIES = 512 };

static struct trace_entry ring[ENTRIES];
static uint32_t next; /* the sequence number of the next entry */

void trace_clear(void)
{
    uint32_t irq = rv_irq_save();
    next = 0;
    rv_irq_restore(irq);
}

void trace_add(enum trace_kind kind, uint16_t a, const uint8_t *data)
{
    uint32_t ms = Clock_GetMicroseconds() / 1000;
    uint32_t irq = rv_irq_save();
    struct trace_entry *e = ring + next++ % ENTRIES;
    e->ms = ms;
    e->kind = (uint8_t)kind;
    e->a = a;
    for (int i = 0; i < 4; i++)
        e->data[i] = data ? data[i] : 0;
    rv_irq_restore(irq);
}

/* Control messages: 40 40, length and id, each big-endian. */
void trace_messages(enum trace_kind kind, const uint8_t *p, size_t bytes)
{
    while (bytes >= 6 && p[0] == 0x40 && p[1] == 0x40) {
        size_t len = (size_t)p[2] << 8 | p[3];
        trace_add(kind, (uint16_t)(p[4] << 8 | p[5]), NULL);
        if (len < 6 || len > bytes)
            return;
        p += len;
        bytes -= len;
    }
}

uint32_t trace_first(void)
{
    uint32_t irq = rv_irq_save();
    uint32_t first = next > ENTRIES ? next - ENTRIES : 0;
    rv_irq_restore(irq);
    return first;
}

int trace_get(uint32_t *seq, struct trace_entry *entry)
{
    uint32_t irq = rv_irq_save();
    if (*seq + ENTRIES < next)
        *seq = next - ENTRIES;
    int ok = *seq < next;
    if (ok)
        *entry = ring[(*seq)++ % ENTRIES];
    rv_irq_restore(irq);
    return ok;
}

static const char *const routes[] = {"no interface", "waiting", "iAP2", "iAP2 up", "iAP1",
                                     "failed"};

void trace_format(const struct trace_entry *e, char *out, uint32_t capacity)
{
    unsigned long s = e->ms / 1000, ms = e->ms % 1000;
    const uint8_t *d = e->data;
    switch (e->kind) {
    case TRACE_ACTIVE:
        rv_format(out, capacity, "%lu.%03lu USB active%s", s, ms, e->a ? ", high speed" : "");
        break;
    case TRACE_INACTIVE:
        rv_format(out, capacity, "%lu.%03lu USB inactive", s, ms);
        break;
    case TRACE_DETECT:
        rv_format(out, capacity, "%lu.%03lu iAP2 detect %s", s, ms,
                  e->a ? "answered" : "left for iAP1");
        break;
    case TRACE_RX:
    case TRACE_TX:
        rv_format(out, capacity, "%lu.%03lu %s ctl %02x seq %u ack %u session %u, %u bytes", s,
                  ms, e->kind == TRACE_RX ? "car" : "iPod", d[0], d[1], d[2], d[3], e->a);
        break;
    case TRACE_MESSAGE_RX:
    case TRACE_MESSAGE_TX:
        rv_format(out, capacity, "%lu.%03lu %s message %04x", s, ms,
                  e->kind == TRACE_MESSAGE_RX ? "car" : "iPod", e->a);
        break;
    case TRACE_BAD:
        rv_format(out, capacity, "%lu.%03lu unreadable packet, %u bytes: %02x %02x %02x %02x", s,
                  ms, e->a, d[0], d[1], d[2], d[3]);
        break;
    case TRACE_ROUTE:
        rv_format(out, capacity, "%lu.%03lu %s", s, ms, e->a < 6 ? routes[e->a] : "?");
        break;
    case TRACE_STALL:
        rv_format(out, capacity, "%lu.%03lu iAP2 stalled: %s, reconnecting for iAP1", s, ms,
                  route_why_text((uint8_t)e->a));
        break;
    default:
        rv_format(out, capacity, "%lu.%03lu failed: %s", s, ms, route_why_text((uint8_t)e->a));
        break;
    }
}
