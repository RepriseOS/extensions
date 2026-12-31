/* SPDX-License-Identifier: GPL-3.0-only */
#include "trace.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_system.h"
#include "route.h"

struct trace {
    uint32_t next; /* the sequence number of the next entry */
    struct trace_entry ring[TRACE_HEAD + TRACE_TAIL];
};

/* Shared under rv_irq_save. */
static struct trace *trace;

static struct trace_entry *slot(uint32_t seq)
{
    return trace->ring + (seq < TRACE_HEAD ? seq : TRACE_HEAD + (seq - TRACE_HEAD) % TRACE_TAIL);
}

void trace_open(rv_extension_handle self)
{
    if (trace)
        return;
    struct trace *made = rv_alloc(self, sizeof *made), *spare = made;
    uint32_t irq = rv_irq_save();
    if (!trace) {
        trace = made;
        spare = NULL;
    }
    rv_irq_restore(irq);
    if (spare)
        rv_free(self, spare);
}

void *trace_take(void)
{
    uint32_t irq = rv_irq_save();
    void *block = trace;
    trace = NULL;
    rv_irq_restore(irq);
    return block;
}

void trace_clear(void)
{
    uint32_t irq = rv_irq_save();
    if (trace)
        trace->next = 0;
    rv_irq_restore(irq);
}

void trace_add(enum trace_kind kind, uint16_t a, const uint8_t *data)
{
    uint32_t ms = rv_clock_us() / 1000;
    uint32_t irq = rv_irq_save();
    if (trace) {
        struct trace_entry *e = slot(trace->next++);
        e->ms = ms;
        e->kind = (uint8_t)kind;
        e->a = a;
        for (int i = 0; i < 4; i++)
            e->data[i] = data ? data[i] : 0;
    }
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
    uint32_t next = trace ? trace->next : 0;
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

/* The trace clock: rv_clock_us / 1000, which wraps after this. */
#define CLOCK_WRAP_MS 4294967u
#define DAY_MS 86400000u
/* The longest a log takes to write. */
#define LATE_MS 60000u

void trace_stamp(uint32_t ms, char *out, uint32_t capacity, uint32_t now_ms, uint32_t now_day_ms)
{
    uint32_t ago = (now_ms + CLOCK_WRAP_MS - ms) % CLOCK_WRAP_MS;
    /* An event that came in after the clock was read. */
    if (ago > CLOCK_WRAP_MS - LATE_MS)
        ago = 0;
    uint32_t at = (now_day_ms + DAY_MS - ago) % DAY_MS;
    rv_format(out, capacity, "%02lu:%02lu:%02lu.%03lu", (unsigned long)(at / 3600000),
              (unsigned long)(at / 60000 % 60), (unsigned long)(at / 1000 % 60),
              (unsigned long)(at % 1000));
}

void trace_format(const struct trace_entry *e, char *out, uint32_t capacity, uint32_t now_ms,
                  uint32_t now_day_ms)
{
    char s[16];
    trace_stamp(e->ms, s, sizeof s, now_ms, now_day_ms);
    const uint8_t *d = e->data;
    switch (e->kind) {
    case TRACE_ACTIVE:
        rv_format(out, capacity, "%s USB active%s", s, e->a ? ", high speed" : "");
        break;
    case TRACE_INACTIVE:
        rv_format(out, capacity, "%s USB inactive", s);
        break;
    case TRACE_DETECT:
        rv_format(out, capacity, "%s iAP2 detect %s", s,
                  e->a ? "answered" : "left for iAP1");
        break;
    case TRACE_RX:
    case TRACE_TX:
        rv_format(out, capacity, "%s %s ctl %02x seq %u ack %u session %u, %u bytes", s,
                  e->kind == TRACE_RX ? "car" : "iPod", d[0], d[1], d[2], d[3], e->a);
        break;
    case TRACE_MESSAGE_RX:
    case TRACE_MESSAGE_TX:
        rv_format(out, capacity, "%s %s message %04x", s,
                  e->kind == TRACE_MESSAGE_RX ? "car" : "iPod", e->a);
        break;
    case TRACE_BAD:
        rv_format(out, capacity, "%s unreadable packet, %u bytes: %02x %02x %02x %02x", s,
                  e->a, d[0], d[1], d[2], d[3]);
        break;
    case TRACE_ROUTE:
        rv_format(out, capacity, "%s %s", s, e->a < 6 ? routes[e->a] : "?");
        break;
    case TRACE_STALL:
        rv_format(out, capacity, "%s iAP2 stalled: %s, reconnecting for %s", s,
                  route_why_text((uint8_t)e->a), d[0] ? "iAP2" : "iAP1");
        break;
    case TRACE_SKIPPED:
        rv_format(out, capacity, "%s [%u events left out]", s, e->a);
        break;
    default:
        rv_format(out, capacity, "%s failed: %s", s, route_why_text((uint8_t)e->a));
        break;
    }
}
