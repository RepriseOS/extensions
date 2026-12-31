// SPDX-License-Identifier: GPL-3.0-only
/* The log of a host's first USB requests, with those of a 2023 Ram 1500. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osos-2.0.5.h"
#include "requests.h"

static uint32_t clock_now, answer;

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

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    (void)next, (void)a, (void)b, (void)c, (void)d, (void)e, (void)f;
    return answer;
}

static int blocks, no_memory;

void *(rv_alloc)(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    blocks += !no_memory;
    return no_memory ? NULL : calloc(1, bytes);
}

void(rv_free)(rv_extension_handle self, void *block)
{
    (void)self;
    blocks--;
    free(block);
}

static uint8_t usb[USBDevice_bytes];

static void send(int read, const char *setup, uint32_t reply)
{
    memcpy(usb + USBDevice_setup, setup, 8);
    answer = reply;
    uint32_t length = 0;
    assert((read ? requests_on_read(usb, &length, NULL) : requests_on_no_data(usb, NULL)) ==
           reply);
}

static void expect(uint32_t index, const char *text)
{
    struct request r;
    char line[96];
    assert(requests_get(index, &r));
    requests_format(&r, line, sizeof line);
    if (strcmp(line, text)) {
        printf("got  %s\nwant %s\n", line, text);
        assert(0);
    }
}

int main(void)
{
    send(1, "\x80\x06\x00\x01\x00\x00\x12\x00", 1);
    assert(!requests_count());
    printf("ok   nothing is kept while recording is off\n");

    assert(!blocks);
    requests_record(1);
    clock_now = 5000;
    send(1, "\x80\x06\x00\x01\x00\x00\x12\x00", 1);
    send(0, "\x00\x09\x01\x00\x00\x00\x00\x00", 1);
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 0);
    send(1, "\xa1\xfe\x00\x00\x00\x00\x01\x00", 1);
    expect(0, "USB 80 06 value 0100 index 0000 length 18 (device descriptor)");
    expect(1, "USB 00 09 value 0001 index 0000 length 0 (picks a configuration)");
    expect(2, "USB c0 53 value 0000 index 0000 length 4 (vendor), refused");
    expect(3, "USB a1 fe value 0000 index 0000 length 1 (disk: Get Max LUN)");
    struct request r;
    assert(requests_get(0, &r) && r.ms == 5);
    assert(!requests_get(4, &r));
    printf("ok   requests carry their setup packet, time and answer\n");

    requests_date(8, 1000);
    assert(requests_get(0, &r) && r.day_ms == 997);
    requests_date(9000, 9000);
    assert(requests_get(0, &r) && r.day_ms == 997);
    clock_now = 9001000;
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 1);
    requests_date(9000, 1);
    assert(requests_get(4, &r) && r.day_ms == 1);
    requests_clear();
    /* Whole seconds of the day, read in two polls: the gap stays exact. */
    clock_now = 10040000;
    send(1, "\x80\x06\x00\x01\x00\x00\x12\x00", 1);
    requests_date(10050, 10000);
    clock_now = 11060000;
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 1);
    requests_date(11100, 11000);
    assert(requests_get(0, &r) && r.day_ms == 9990);
    assert(requests_get(1, &r) && r.day_ms == 11010);
    /* The clock wrapped twice between two requests. */
    clock_now = 11061000;
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 1);
    requests_date(11061, 9000000);
    assert(requests_get(2, &r) && r.day_ms == 9000000);
    requests_clear();
    clock_now = 4294966000u;
    send(1, "\x80\x06\x00\x01\x00\x00\x12\x00", 1);
    requests_date(2, 0);
    assert(requests_get(0, &r) && r.day_ms == 86400000 - 3);
    requests_clear();
    for (int i = 0; i < 4; i++)
        send(1, "\x80\x06\x00\x01\x00\x00\x12\x00", 1);
    printf("ok   a request keeps the time of day it came in\n");

    for (int i = 0; i < REQUESTS; i++)
        send(0, "\x01\x0b\x01\x00\x01\x00\x00\x00", 1);
    assert(requests_count() == REQUESTS + 4);
    assert(requests_get(REQUESTS - 1, &r) && !requests_get(REQUESTS, &r));
    expect(0, "USB 80 06 value 0100 index 0000 length 18 (device descriptor)");
    uint32_t total;
    struct request_list *taken = requests_take(&total);
    assert(total == REQUESTS + 4 && taken->kept == REQUESTS);
    assert(!requests_count() && !requests_get(0, &r));
    assert(taken->requests[0].setup[0] == 0x80);
    assert(taken->requests[REQUESTS - 1].setup[1] == 0x0b);
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 1);
    assert(requests_count() == 1 && taken->requests[0].setup[0] == 0x80);
    (rv_free)(NULL, taken);
    requests_clear();
    assert(!requests_count() && !blocks);
    assert(!requests_take(&total) && !total);
    /* Without memory the requests only count. */
    no_memory = 1;
    send(1, "\xc0\x53\x00\x00\x00\x00\x04\x00", 1);
    assert(!requests_take(&total) && total == 1);
    printf("ok   the first requests of a plug stay\n");
    printf("iAP2 request tests passed\n");
    return 0;
}
