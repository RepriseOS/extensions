// SPDX-License-Identifier: GPL-3.0-only
/* The protocol choice per plug: iAP2 cars, iAP1 cars, stalls and their
 * fallback, cars that reset USB, and silent hosts. */
#include <assert.h>
#include <stdio.h>

#include "route.h"

static const struct route_link down = {0, 0, 0, 0, 0, 0};
static const struct route_link up = {1, 0, 0, 0, 0, 0};
static const struct route_link authenticated = {1, 1, 0, 0, 0, 0};
static const struct route_link identified = {1, 1, 1, 0, 0, 0};

/* Ticks every 20 ms from `from` to `to`; the actions of the last one that
 * had any. */
static uint32_t deaf_since; /* 0: the car hears the iPod */

static uint32_t run(struct route_state *r, uint32_t from, uint32_t to,
                    const struct route_link *l, uint32_t passed)
{
    uint32_t seen = 0;
    for (uint32_t ms = from; ms <= to; ms += 20) {
        struct route_link now = *l;
        now.heard_ms = deaf_since && ms > deaf_since ? deaf_since : ms;
        uint32_t a = route_tick(r, ms, &now, passed);
        if (a)
            seen = a;
    }
    return seen;
}

static void iap2_car(void)
{
    struct route_state r;
    route_init(&r);
    assert(route_active(&r, 1000000, 0) == (ACT_RELEASE_TX | ACT_RESET));
    assert(r.route == ROUTE_WAITING && r.new_plug);
    run(&r, 0, 200, &down, 0);
    assert(route_detect(&r) == (ACT_CLAIM_TX | ACT_ANSWER));
    assert(r.route == ROUTE_IAP2);
    assert(route_link_packet(&r) == ACT_ANSWER);
    run(&r, 220, 600, &up, 0);
    run(&r, 600, 900, &authenticated, 0);
    assert(run(&r, 900, 20000, &identified, 0) == 0);
    assert(r.route == ROUTE_IAP2_UP && !r.fallback);
    printf("ok   iAP2 car\n");
}

static void iap1_car(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 7);
    run(&r, 0, 1000, &down, 7);
    assert(r.route == ROUTE_WAITING);
    assert(run(&r, 1000, 30000, &down, 9) == 0);
    assert(r.route == ROUTE_IAP1);
    /* A detect after iAP1 started goes unanswered. */
    assert(route_detect(&r) == 0);
    printf("ok   iAP1 car\n");
}

static void silent_host(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    assert(run(&r, 0, 19980, &down, 0) == 0);
    assert(route_tick(&r, 20020, &down, 0) == ACT_FAILED);
    assert(r.route == ROUTE_FAILED && r.failure == WHY_NO_MESSAGES);
    assert(route_tick(&r, 20040, &down, 0) == 0);
    printf("ok   silent host fails once\n");
}

/* Stalls fall back to iAP1: unanswered detect, reconnect, Apple's iAP. */
static void stall(const struct route_link *l, uint32_t until, uint8_t why)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    run(&r, 0, 100, &down, 0);
    route_detect(&r);
    uint32_t a = run(&r, 100, until, l, 0);
    assert(a == (ACT_RELEASE_TX | ACT_RESET | ACT_RECONNECT));
    assert(r.fallback && r.stall == why && r.route == ROUTE_WAITING);
    route_reconnecting(&r, 2000000, 1);
    route_inactive(&r, 2000100);
    route_active(&r, 2600000, 0);
    assert(!r.new_plug && r.fallback && r.stall == why);
    assert(route_detect(&r) == 0);
    assert(route_link_packet(&r) == 0);
    run(&r, 0, 2000, &down, 3);
    assert(r.route == ROUTE_IAP1);
}

static void stalls(void)
{
    stall(&down, ROUTE_SYN_MS + 200, WHY_NO_SYN);
    printf("ok   no SYN after the detect falls back\n");
    stall(&up, ROUTE_AUTHENTICATION_MS + 400, WHY_NO_AUTHENTICATION);
    printf("ok   no authentication falls back (no certificate)\n");
    stall(&authenticated, ROUTE_IDENTIFICATION_MS + 400, WHY_NO_IDENTIFICATION);
    printf("ok   no identification falls back\n");
}

static void link_retries(void)
{
    struct route_state r;
    struct route_link l = {1, 1, 0, 1, 0, 0};
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    assert(route_tick(&r, 20, &l, 0) == 0);
    assert(route_tick(&r, 40, &up, 0) == 0);
    assert(route_tick(&r, 60, &l, 0) & ACT_RECONNECT);
    assert(r.stall == WHY_LINK_RETRIES);
    printf("ok   link retries run out twice\n");
}

static void usb_resets(void)
{
    struct route_state r;
    route_init(&r);
    uint32_t us = 1000000;
    for (int i = 0; i < ROUTE_ATTEMPTS; i++) {
        route_active(&r, us, 0);
        route_detect(&r);
        route_tick(&r, 20, &up, 0);
        route_inactive(&r, us + 500000);
        us += 1000000;
    }
    route_active(&r, us, 0);
    assert(!r.new_plug && r.fallback && r.stall == WHY_USB_RESETS);
    assert(route_detect(&r) == 0);
    printf("ok   a car that resets USB during iAP2 twice gets iAP1\n");
}

static void new_plug(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    run(&r, 0, ROUTE_SYN_MS + 200, &down, 0);
    assert(r.fallback);
    /* Unplugged, and plugged in again much later. */
    route_inactive(&r, 2000000);
    route_active(&r, 2000000 + ROUTE_SAME_PLUG_US + 1, 0);
    assert(r.new_plug && !r.fallback && r.stall == WHY_NONE);
    assert(route_detect(&r) & ACT_ANSWER);
    /* A failed reconnect leaves the plug to the interface's timing. */
    route_reconnecting(&r, 9000000, 0);
    route_inactive(&r, 9000000);
    route_active(&r, 9000000 + ROUTE_SAME_PLUG_US + 1, 0);
    assert(r.new_plug);
    printf("ok   a later plug tries iAP2 again\n");
}

static void syn_without_detect(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    assert(route_link_packet(&r) == (ACT_CLAIM_TX | ACT_ANSWER));
    assert(r.route == ROUTE_IAP2);
    printf("ok   a car that opens with SYN runs iAP2\n");
}

static void clock_wrap(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 0xfffff000u, 0);
    route_inactive(&r, 0xfffff100u);
    route_active(&r, 0x00001000u, 0);
    assert(!r.new_plug);
    printf("ok   the microsecond clock wraps inside a plug\n");
}

/* A detect before the connection's first tick: the deadlines start at the
 * tick, whatever the clock read on the last plug. */
static void early_detect(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    run(&r, 0, 20000, &down, 5);
    route_inactive(&r, 2000000);
    route_active(&r, 9000000, 5);
    assert(route_detect(&r) & ACT_ANSWER);
    assert(run(&r, 100, 1000, &down, 5) == 0);
    assert(r.route == ROUTE_IAP2);
    printf("ok   a detect before the first tick gets the full SYN deadline\n");
}

static void late_car(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    run(&r, 0, 20100, &down, 0);
    assert(r.route == ROUTE_FAILED);
    assert(route_detect(&r) == (ACT_CLAIM_TX | ACT_ANSWER));
    assert(r.route == ROUTE_IAP2);
    route_init(&r);
    route_active(&r, 1000000, 0);
    run(&r, 0, 20100, &down, 0);
    run(&r, 20100, 20200, &down, 2);
    assert(r.route == ROUTE_IAP1);
    printf("ok   a car that speaks after the failure still connects\n");
}

static void link_lost(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    run(&r, 0, 400, &identified, 0);
    assert(r.route == ROUTE_IAP2_UP);
    assert(route_tick(&r, 420, &down, 0) == ACT_MEDIA);
    assert(r.route == ROUTE_IAP2);
    assert(run(&r, 440, 440 + ROUTE_SYN_MS + 100, &down, 0) & ACT_RECONNECT);
    assert(r.stall == WHY_NO_SYN);
    printf("ok   a link lost after identification falls back\n");
}

static void idle_forgets(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    run(&r, 0, ROUTE_SYN_MS + 200, &down, 0);
    route_inactive(&r, 2000000);
    route_idle(&r, 2000000 + ROUTE_SAME_PLUG_US, 0);
    assert(!r.inactive_us);
    route_active(&r, 2000000 + 1000, 0);
    assert(r.new_plug && !r.fallback);
    printf("ok   the UI timer forgets an old unplug\n");
}

/* A car that resets USB during iAP2 and takes five seconds to come back, with
 * the UI timer in between. */
static void slow_resets(int cable)
{
    struct route_state r;
    route_init(&r);
    uint32_t us = 1000000;
    for (int i = 0; i < ROUTE_ATTEMPTS; i++) {
        route_active(&r, us, 0);
        assert(route_detect(&r) & ACT_ANSWER);
        run(&r, 0, 500, &up, 0);
        us += 500000;
        route_inactive(&r, us);
        for (uint32_t end = us + 5000000; us < end; us += 50000)
            route_idle(&r, us, cable);
    }
    route_active(&r, us, 0);
    assert(r.new_plug == !cable && r.fallback == cable);
    assert(r.stall == (cable ? WHY_USB_RESETS : WHY_NONE));
    /* The fallback lasts while the cable is in. */
    route_inactive(&r, us);
    for (uint32_t end = us + 60000000; us < end; us += 50000)
        route_idle(&r, us, cable);
    route_active(&r, us, 0);
    assert(r.fallback == cable);
}

/* iAP2 that came up clears the count, and its next connection is a new plug. */
static void good_connection_forgives(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    run(&r, 0, 500, &up, 0);
    route_inactive(&r, 2000000);
    route_active(&r, 2500000, 0);
    assert(r.attempts == 1);
    route_detect(&r);
    run(&r, 0, 500, &identified, 0);
    assert(r.route == ROUTE_IAP2_UP && r.attempts == 0);
    route_inactive(&r, 4000000);
    route_idle(&r, 4000000 + ROUTE_SAME_PLUG_US, 1);
    route_active(&r, 4000000 + ROUTE_SAME_PLUG_US + 1, 0);
    assert(r.new_plug);
    printf("ok   a connection that came up clears the failed ones\n");
}

/* A failed iAP2 more than a minute ago does not count. */
static void old_failures_expire(void)
{
    struct route_state r;
    route_init(&r);
    uint32_t us = 1000000;
    route_active(&r, us, 0);
    route_detect(&r);
    run(&r, 0, 500, &up, 0);
    route_inactive(&r, us);
    for (uint32_t end = us + ROUTE_FAILED_PLUG_US + 5000000; us < end; us += 50000)
        route_idle(&r, us, 1);
    route_active(&r, us, 0);
    assert(r.new_plug && !r.attempts);
    printf("ok   failed connections expire after a minute\n");
}

static void repeated_detects(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    /* Before the SYN the car waits for the echo. */
    for (uint32_t ms = 0; ms < 5000; ms += 500) {
        assert(route_detect(&r) & ACT_ANSWER);
        assert(run(&r, ms, ms + 480, &down, 0) == 0);
    }
    assert(r.route == ROUTE_IAP2 && !r.fallback);
    /* With the link up it starts over. */
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    assert(run(&r, 0, 1980, &up, 0) == 0);
    route_detect(&r);
    assert(run(&r, 2000, 3980, &up, 0) == 0);
    route_detect(&r);
    assert(route_tick(&r, 4000, &up, 0) & ACT_RECONNECT);
    assert(r.fallback && r.stall == WHY_DETECTS);
    printf("ok   a car that starts over twice gets iAP1\n");
}

static void blocked_send(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_detect(&r);
    run(&r, 0, 500, &up, 0);
    route_blocked(&r);
    /* The tick after the send ended finds a missed deadline. */
    assert(route_tick(&r, 7000, &up, 0) == 0);
    assert(r.route == ROUTE_IAP2 && r.stall == WHY_BLOCKED);
    route_reconnecting(&r, 7000000, 1);
    route_inactive(&r, 7000100);
    route_active(&r, 7600000, 0);
    assert(!r.new_plug && r.fallback && r.stall == WHY_BLOCKED);
    assert(route_detect(&r) == 0);
    run(&r, 0, 1000, &down, 2);
    assert(r.route == ROUTE_IAP1);
    printf("ok   a car that stops reading gets iAP1\n");
}

/* One plug: iAP2 up for `ms`, then the car hears nothing. The link notices
 * after eleven seconds. */
static uint32_t go_deaf(struct route_state *r, uint32_t ms)
{
    struct route_link deaf = {0, 0, 0, 1, 1, ms};
    assert(route_detect(r) & ACT_ANSWER);
    deaf_since = ms;
    assert(run(r, 0, ms + 11000, &identified, 0) == 0);
    deaf_since = 0;
    uint32_t actions = route_tick(r, ms + 11020, &deaf, 0);
    /* The car goes on sending until USB is down. */
    assert(route_link_packet(r) == 0 && route_detect(r) == 0 && r->route == ROUTE_WAITING);
    return actions;
}

static void reconnected(struct route_state *r, uint32_t us)
{
    route_reconnecting(r, us, 1);
    route_inactive(r, us + 100);
    route_active(r, us + 600000, 0);
    assert(!r->new_plug);
}

/* iAP2 that worked comes back after a stall; two reconnects that lead nowhere
 * end in iAP1. */
static void recovery(void)
{
    const uint32_t again = ACT_RELEASE_TX | ACT_RESET | ACT_RECONNECT;
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    for (uint32_t i = 1; i < 6; i++) {
        assert(go_deaf(&r, ROUTE_WORKS_MS + 100) == again);
        assert(!r.fallback && r.stall == WHY_DEAF && r.recoveries == 1);
        reconnected(&r, i * 20000000);
    }
    /* A link that ran out of retries, with no new SYN. */
    route_detect(&r);
    run(&r, 0, ROUTE_WORKS_MS + 100, &identified, 0);
    assert(route_tick(&r, 11000, &down, 0) == ACT_MEDIA);
    assert(run(&r, 11020, 11020 + ROUTE_SYN_MS + 100, &down, 0) == again);
    assert(!r.fallback && r.stall == WHY_NO_SYN);
    reconnected(&r, 200000000);
    /* It identifies and goes deaf at once. */
    assert(go_deaf(&r, 1000) == again && !r.fallback);
    reconnected(&r, 220000000);
    assert(go_deaf(&r, 1000) == again && r.fallback);
    reconnected(&r, 240000000);
    assert(route_detect(&r) == 0);
    /* A send left unread follows the same rule. */
    route_inactive(&r, 260000000);
    route_active(&r, 270000000, 0);
    route_detect(&r);
    run(&r, 0, ROUTE_WORKS_MS + 100, &identified, 0);
    route_blocked(&r);
    assert(!r.fallback && r.recoveries == 1 && route_tick(&r, 20000, &identified, 0) == 0);
    /* Two sends left unread before it identifies: no USB reset of the car's. */
    r.recoveries = 0;
    reconnected(&r, 280000000);
    for (uint32_t i = 1; i <= ROUTE_ATTEMPTS; i++) {
        assert(route_detect(&r) & ACT_ANSWER);
        run(&r, 0, 500, &up, 0);
        route_blocked(&r);
        assert(!r.fallback && r.recoveries == i);
        reconnected(&r, 280000000 + i * 10000000);
        assert(!r.fallback && r.stall == WHY_BLOCKED && !r.attempts);
    }
    /* A reconnect that USB refused leaves the car its next try. */
    route_init(&r);
    route_active(&r, 1000000, 0);
    assert(go_deaf(&r, ROUTE_WORKS_MS + 100) == again);
    route_reconnecting(&r, 2000000, 0);
    assert(route_detect(&r) & ACT_ANSWER);
    /* The next plug starts over. */
    route_inactive(&r, 300000000);
    route_active(&r, 300000000 + ROUTE_SAME_PLUG_US + 1, 0);
    assert(r.new_plug && !r.works && !r.recoveries);
    assert(go_deaf(&r, 1000) == again && r.fallback);
    printf("ok   iAP2 that worked reconnects as iAP2\n");
}

/* The cable comes out during a reconnect: the plug is forgotten once the
 * reconnect's window is over. */
static void reconnect_unplugged(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_reconnecting(&r, 2000000, 1);
    route_inactive(&r, 2100000);
    route_idle(&r, 2000000 + ROUTE_RECONNECT_US - 1, 0);
    assert(r.reconnecting && r.inactive_us);
    route_idle(&r, 2000000 + ROUTE_RECONNECT_US, 0);
    assert(!r.reconnecting && !r.inactive_us);
    printf("ok   a reconnect that leads nowhere ends\n");
}

static void no_memory(void)
{
    struct route_state r;
    route_init(&r);
    route_active(&r, 1000000, 0);
    route_no_memory(&r);
    run(&r, 0, 200, &down, 0);
    assert(route_detect(&r) == 0 && route_link_packet(&r) == 0);
    assert(run(&r, 200, 1000, &down, 2) == 0);
    assert(r.route == ROUTE_IAP1 && r.stall == WHY_NO_MEMORY);
    /* The next plug tries again. */
    route_inactive(&r, 5000000);
    route_active(&r, 5000000 + ROUTE_SAME_PLUG_US + 1, 2);
    assert(route_detect(&r) == (ACT_CLAIM_TX | ACT_ANSWER) && r.stall == WHY_NONE);
    printf("ok   a plug without memory gets iAP1\n");
}

int main(void)
{
    iap2_car();
    iap1_car();
    silent_host();
    stalls();
    link_retries();
    usb_resets();
    new_plug();
    syn_without_detect();
    clock_wrap();
    early_detect();
    late_car();
    link_lost();
    idle_forgets();
    slow_resets(1);
    printf("ok   slow USB resets add up while the cable is in\n");
    slow_resets(0);
    printf("ok   the cable out starts a new plug\n");
    good_connection_forgives();
    old_failures_expire();
    repeated_detects();
    blocked_send();
    recovery();
    reconnect_unplugged();
    no_memory();
    printf("iAP2 route tests passed\n");
    return 0;
}
