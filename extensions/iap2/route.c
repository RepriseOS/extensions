/* SPDX-License-Identifier: GPL-3.0-only */
#include "route.h"

static const char *const why_texts[] = {
    [WHY_NONE] = "none",
    [WHY_NO_SYN] = "no SYN after the detect",
    [WHY_NO_AUTHENTICATION] = "authentication did not finish",
    [WHY_NO_IDENTIFICATION] = "identification did not finish",
    [WHY_LINK_RETRIES] = "link retries ran out twice",
    [WHY_USB_RESETS] = "the car reset USB during iAP2 twice",
    [WHY_NO_MESSAGES] = "no iAP messages",
    [WHY_DETECTS] = "the car started over during iAP2 twice",
    [WHY_BLOCKED] = "the car stopped reading",
    [WHY_DEAF] = "the car stopped hearing the iPod",
    [WHY_NO_MEMORY] = "no memory for iAP2",
};

const char *route_why_text(uint8_t why)
{
    return why < sizeof why_texts / sizeof why_texts[0] ? why_texts[why] : "?";
}

void route_init(struct route_state *r)
{
    *r = (struct route_state){0};
}

static void start_link(struct route_state *r)
{
    r->link_up = r->authenticated = r->exhausted = r->link_resets = 0;
}

uint32_t route_active(struct route_state *r, uint32_t us, uint32_t passed)
{
    int rejoin = r->reconnecting && us - r->reconnect_us < ROUTE_RECONNECT_US;
    int same_plug = rejoin || (r->inactive_us && us - r->inactive_us < ROUTE_SAME_PLUG_US);
    r->reconnecting = 0;
    r->new_plug = !same_plug;
    if (!same_plug) {
        r->fallback = 0;
        r->attempts = 0;
        r->works = r->recoveries = 0;
        r->stall = WHY_NONE;
    } else if (r->attempts >= ROUTE_ATTEMPTS && !r->fallback) {
        r->fallback = 1;
        r->stall = WHY_USB_RESETS;
    }
    r->route = ROUTE_WAITING;
    r->failure = WHY_NONE;
    r->reconnect_due = 0;
    r->started = 0;
    r->restarts = 0;
    r->passed = passed;
    start_link(r);
    return ACT_RELEASE_TX | ACT_RESET;
}

void route_no_memory(struct route_state *r)
{
    r->fallback = 1;
    r->stall = WHY_NO_MEMORY;
}

uint32_t route_inactive(struct route_state *r, uint32_t us)
{
    if (r->route == ROUTE_IAP2 && !r->reconnect_due)
        r->attempts++;
    r->route = ROUTE_IDLE;
    r->reconnect_due = 0;
    r->inactive_us = us ? us : 1;
    r->ended_us = us;
    return ACT_RESET;
}

void route_reconnecting(struct route_state *r, uint32_t us, int started)
{
    r->reconnecting = (uint8_t)started;
    if (!started)
        r->reconnect_due = 0;
    r->reconnect_us = us;
}

/* iAP2 stalled: iAP2 again with a car it worked with, else iAP1 for the rest of
 * the plug. */
static void stalled(struct route_state *r, uint8_t why)
{
    if (r->works && r->recoveries < ROUTE_ATTEMPTS)
        r->recoveries++;
    else
        r->fallback = 1;
    r->stall = why;
    r->reconnect_due = 1;
}

void route_blocked(struct route_state *r)
{
    if (!r->reconnect_due) /* a stall in the same moment came first */
        stalled(r, WHY_BLOCKED);
}

void route_idle(struct route_state *r, uint32_t us, int cable)
{
    /* The accessory did not come back after the reconnect. */
    if (r->reconnecting && us - r->reconnect_us >= ROUTE_RECONNECT_US)
        r->reconnecting = 0;
    if (cable && r->route == ROUTE_IDLE && r->inactive_us &&
        (r->fallback || (r->attempts && us - r->ended_us < ROUTE_FAILED_PLUG_US))) {
        r->inactive_us = us ? us : 1;
        return;
    }
    if (r->route == ROUTE_IDLE && r->inactive_us && !r->reconnecting &&
        us - r->inactive_us >= ROUTE_SAME_PLUG_US)
        r->inactive_us = 0;
}

static int may_start(const struct route_state *r)
{
    return !r->fallback && !r->reconnect_due && (r->route == ROUTE_WAITING || r->route == ROUTE_FAILED);
}

static uint32_t start_iap2(struct route_state *r)
{
    r->route = ROUTE_IAP2;
    r->detect_due = 1;
    start_link(r);
    return ACT_CLAIM_TX | ACT_ANSWER;
}

uint32_t route_detect(struct route_state *r)
{
    if (may_start(r))
        return start_iap2(r);
    /* A car that waits for the echo may repeat the detect. One that had the
     * link and sends it again starts over. */
    if (r->route == ROUTE_IAP2 && r->link_up)
        r->restarts++;
    /* A detect during iAP2 starts the link again. */
    if (r->route == ROUTE_IAP2 || r->route == ROUTE_IAP2_UP)
        return ACT_RESET | start_iap2(r);
    return 0;
}

uint32_t route_link_packet(struct route_state *r)
{
    if (r->route == ROUTE_IAP2 || r->route == ROUTE_IAP2_UP)
        return ACT_ANSWER;
    /* A car that opens with SYN skips the detect. */
    return may_start(r) ? start_iap2(r) : 0;
}

/* USB reconnects for the next protocol. */
static uint32_t fall_back(struct route_state *r, uint8_t why, uint32_t passed)
{
    stalled(r, why);
    /* Apple's iAP messages from before the stall do not count as iAP1. */
    r->passed = passed;
    r->route = ROUTE_WAITING;
    /* The next protocol gets its own twenty seconds. */
    r->started = 0;
    return ACT_RELEASE_TX | ACT_RESET | ACT_RECONNECT;
}

static uint32_t watch_iap2(struct route_state *r, uint32_t ms, const struct route_link *l,
                           uint32_t passed)
{
    /* route_blocked ended iAP2; the reconnect is on its way. */
    if (r->reconnect_due)
        return 0;
    if (r->restarts >= ROUTE_ATTEMPTS)
        return fall_back(r, WHY_DETECTS, passed);
    if (r->detect_due) {
        r->detect_due = 0;
        r->detect_ms = ms;
    }
    if (l->deaf)
        return fall_back(r, WHY_DEAF, passed);
    /* The car dropped the link after identifying: the deadlines start again. */
    if (r->route == ROUTE_IAP2_UP && !l->up && !l->identified) {
        r->route = ROUTE_IAP2;
        r->detect_ms = ms;
        start_link(r);
        return ACT_MEDIA;
    }
    if (l->up && !r->link_up) {
        r->link_up = 1;
        r->link_up_ms = ms;
    }
    r->authenticated |= l->authenticated;
    if (l->exhausted && !r->exhausted) {
        r->exhausted = 1;
        if (++r->link_resets >= ROUTE_ATTEMPTS)
            return fall_back(r, WHY_LINK_RETRIES, passed);
    } else if (!l->exhausted) {
        r->exhausted = 0;
    }
    if (l->identified) {
        if (r->route != ROUTE_IAP2_UP)
            r->up_ms = ms;
        /* The time the car took to go deaf does not count. */
        if ((int32_t)(l->heard_ms - r->up_ms) >= ROUTE_WORKS_MS) {
            r->works = 1;
            r->recoveries = 0;
        }
        r->route = ROUTE_IAP2_UP;
        r->attempts = r->restarts = 0;
        return 0;
    }
    if (r->route == ROUTE_IAP2_UP)
        return 0;
    if (!r->link_up && ms - r->detect_ms > ROUTE_SYN_MS)
        return fall_back(r, WHY_NO_SYN, passed);
    if (r->link_up && !r->authenticated && ms - r->link_up_ms > ROUTE_AUTHENTICATION_MS)
        return fall_back(r, WHY_NO_AUTHENTICATION, passed);
    if (r->link_up && ms - r->link_up_ms > ROUTE_IDENTIFICATION_MS)
        return fall_back(r, WHY_NO_IDENTIFICATION, passed);
    return 0;
}

uint32_t route_tick(struct route_state *r, uint32_t ms, const struct route_link *link,
                    uint32_t passed)
{
    if (r->route == ROUTE_IDLE)
        return 0;
    if (r->route == ROUTE_FAILED) {
        if (passed != r->passed)
            r->route = ROUTE_IAP1;
        return 0;
    }
    if (!r->started) {
        r->started = 1;
        r->started_ms = ms;
    }
    if (r->route == ROUTE_IAP2 || r->route == ROUTE_IAP2_UP)
        return watch_iap2(r, ms, link, passed);
    if (passed != r->passed) {
        r->route = ROUTE_IAP1;
        return 0;
    }
    if (r->route == ROUTE_WAITING && ms - r->started_ms > ROUTE_SILENT_MS) {
        r->route = ROUTE_FAILED;
        r->failure = WHY_NO_MESSAGES;
        return ACT_FAILED;
    }
    return 0;
}
