/* SPDX-License-Identifier: GPL-3.0-only */
#include "trace.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "route.h"

static struct trace_entry ring[TRACE_HEAD + TRACE_TAIL];
static uint32_t next; /* the sequence number of the next entry */

static struct trace_entry *slot(uint32_t seq)
{
    return ring + (seq < TRACE_HEAD ? seq : TRACE_HEAD + (seq - TRACE_HEAD) % TRACE_TAIL);
}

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
    struct trace_entry *e = slot(next++);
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
    return 0;
}

int trace_get(uint32_t *seq, struct trace_entry *entry)
{
    uint32_t irq = rv_irq_save();
    int ok = *seq < next;
    if (ok && *seq >= TRACE_HEAD && *seq + TRACE_TAIL < next) {
        uint32_t skipped = next - TRACE_TAIL - *seq;
        *entry = (struct trace_entry){.ms = slot(next - TRACE_TAIL)->ms,
                                      .kind = TRACE_SKIPPED,
                                      .a = (uint16_t)(skipped > 0xffff ? 0xffff : skipped)};
        *seq = next - TRACE_TAIL;
    } else if (ok) {
        *entry = *slot((*seq)++);
    }
    rv_irq_restore(irq);
    return ok;
}

static const char *const routes[] = {"no interface", "waiting", "iAP2", "iAP2 up", "iAP1",
                                     "failed"};

/* The trace clock: Clock_GetMicroseconds / 1000, which wraps after this. */
#define CLOCK_WRAP_MS 4294967u
#define DAY_MS 86400000u

void trace_format(const struct trace_entry *e, char *out, uint32_t capacity, uint32_t now_ms,
                  uint32_t now_day_ms)
{
    uint32_t ago = (now_ms + CLOCK_WRAP_MS - e->ms) % CLOCK_WRAP_MS;
    uint32_t at = (now_day_ms + DAY_MS - ago % DAY_MS) % DAY_MS;
    unsigned long h = at / 3600000, m = at / 60000 % 60, sec = at / 1000 % 60;
    char stamp[16];
    rv_format(stamp, sizeof stamp, "%02lu:%02lu:%02lu", h, m, sec);
    const char *s = stamp;
    unsigned long ms = at % 1000;
    const uint8_t *d = e->data;
    switch (e->kind) {
    case TRACE_ACTIVE:
        rv_format(out, capacity, "%s.%03lu USB active%s", s, ms, e->a ? ", high speed" : "");
        break;
    case TRACE_INACTIVE:
        rv_format(out, capacity, "%s.%03lu USB inactive", s, ms);
        break;
    case TRACE_DETECT:
        rv_format(out, capacity, "%s.%03lu iAP2 detect %s", s, ms,
                  e->a ? "answered" : "left for iAP1");
        break;
    case TRACE_RX:
    case TRACE_TX:
        rv_format(out, capacity, "%s.%03lu %s ctl %02x seq %u ack %u session %u, %u bytes", s,
                  ms, e->kind == TRACE_RX ? "car" : "iPod", d[0], d[1], d[2], d[3], e->a);
        break;
    case TRACE_MESSAGE_RX:
    case TRACE_MESSAGE_TX:
        rv_format(out, capacity, "%s.%03lu %s message %04x", s, ms,
                  e->kind == TRACE_MESSAGE_RX ? "car" : "iPod", e->a);
        break;
    case TRACE_BAD:
        rv_format(out, capacity, "%s.%03lu unreadable packet, %u bytes: %02x %02x %02x %02x", s,
                  ms, e->a, d[0], d[1], d[2], d[3]);
        break;
    case TRACE_ROUTE:
        rv_format(out, capacity, "%s.%03lu %s", s, ms, e->a < 6 ? routes[e->a] : "?");
        break;
    case TRACE_STALL:
        rv_format(out, capacity, "%s.%03lu iAP2 stalled: %s, reconnecting for iAP1", s, ms,
                  route_why_text((uint8_t)e->a));
        break;
    case TRACE_SKIPPED:
        rv_format(out, capacity, "%s.%03lu [%u events left out]", s, ms, e->a);
        break;
    default:
        rv_format(out, capacity, "%s.%03lu failed: %s", s, ms, route_why_text((uint8_t)e->a));
        break;
    }
}
