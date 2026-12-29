/* SPDX-License-Identifier: GPL-3.0-only */
#include "requests.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_system.h"

static rv_extension_handle self;
/* Shared under rv_irq_save. The USB task makes the list with the first
 * request, the UI task takes it. */
static struct request_list *list;
static uint32_t count;
static volatile uint8_t recording;

void requests_init(rv_extension_handle handle)
{
    self = handle;
}

/* USB task, after the request got its answer. */
static void add(const void *usb, int answered)
{
    const uint8_t *setup = (const uint8_t *)usb + USBDevice_setup;
    uint32_t ms = rv_clock_us() / 1000;
    struct request_list *fresh = list ? NULL : rv_alloc(self, sizeof *fresh);
    uint32_t irq = rv_irq_save();
    if (!list)
        list = fresh;
    if (list && list->kept < REQUESTS) {
        struct request *r = list->requests + list->kept++;
        r->ms = ms;
        memcpy(r->setup, setup, sizeof r->setup);
        r->answered = answered != 0;
        r->dated = 0;
    }
    count++;
    rv_irq_restore(irq);
}

uint32_t requests_on_read(void *usb, uint32_t *length, const void *next)
{
    uint32_t answer = rv_hook_next(next, (uint32_t)(uintptr_t)usb, (uint32_t)(uintptr_t)length, 0, 0, 0, 0);
    if (recording)
        add(usb, answer != 0);
    return answer;
}

uint32_t requests_on_no_data(void *usb, const void *next)
{
    uint32_t answer = rv_hook_next(next, (uint32_t)(uintptr_t)usb, 0, 0, 0, 0, 0);
    if (recording)
        add(usb, answer != 0);
    return answer;
}

void requests_record(int on)
{
    recording = on != 0;
}

void requests_clear(void)
{
    uint32_t total;
    struct request_list *taken = requests_take(&total);
    if (taken)
        rv_free(self, taken);
}

uint32_t requests_count(void)
{
    return count;
}

int requests_get(uint32_t index, struct request *out)
{
    uint32_t irq = rv_irq_save();
    int ok = list && index < list->kept;
    if (ok)
        *out = list->requests[index];
    rv_irq_restore(irq);
    return ok;
}

struct request_list *requests_take(uint32_t *total)
{
    uint32_t irq = rv_irq_save();
    struct request_list *taken = list;
    *total = count;
    list = NULL;
    count = 0;
    rv_irq_restore(irq);
    return taken;
}

/* rv_clock_us / 1000 wraps after this. */
#define CLOCK_WRAP_MS 4294967u
#define DAY_MS 86400000u
#define SECOND_MS 1100u /* a second, and the time between the two clocks */

void requests_date(uint32_t now_ms, uint32_t now_day_ms)
{
    uint32_t irq = rv_irq_save();
    for (uint32_t i = 0; list && i < list->kept; i++) {
        struct request *r = list->requests + i;
        if (r->dated)
            continue;
        uint32_t ago = (now_ms + CLOCK_WRAP_MS - r->ms) % CLOCK_WRAP_MS;
        /* It came in after the clock was read. */
        if (ago > CLOCK_WRAP_MS / 2)
            ago = 0;
        r->day_ms = (now_day_ms + DAY_MS - ago) % DAY_MS;
        if (i) {
            /* The time of day has whole seconds. The clock gives the time
             * since the request before, unless it wrapped. */
            uint32_t since = (r->ms + CLOCK_WRAP_MS - r[-1].ms) % CLOCK_WRAP_MS;
            uint32_t at = (r[-1].day_ms + since) % DAY_MS;
            uint32_t apart = (at + DAY_MS - r->day_ms) % DAY_MS;
            if (apart < SECOND_MS || apart > DAY_MS - SECOND_MS)
                r->day_ms = at;
        }
        r->dated = 1;
    }
    rv_irq_restore(irq);
}

void requests_format(const struct request *r, char *out, uint32_t capacity)
{
    const uint8_t *s = r->setup;
    uint32_t value = s[2] | (uint32_t)s[3] << 8;
    const char *what = "";
    if (s[0] == 0x80 && s[1] == 6) {
        switch (value >> 8) {
        case 1: what = " (device descriptor)"; break;
        case 2: what = " (configuration descriptor)"; break;
        case 3: what = " (string)"; break;
        case 0x0f: what = " (BOS descriptor)"; break;
        }
    } else if (s[0] == 0x00 && s[1] == 9) {
        what = " (picks a configuration)";
    } else if (s[0] == 0xa1 && s[1] == 0xfe) {
        what = " (disk: Get Max LUN)";
    } else if ((s[0] & 0x60) == 0x40) {
        what = " (vendor)";
    }
    rv_format(out, capacity, "USB %02x %02x value %04x index %04x length %u%s%s", s[0], s[1],
              (unsigned)value, (unsigned)(s[4] | s[5] << 8), (unsigned)(s[6] | s[7] << 8), what,
              r->answered ? "" : ", refused");
}
