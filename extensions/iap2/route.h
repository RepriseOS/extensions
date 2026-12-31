/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_ROUTE_H
#define IAP2_ROUTE_H

#include <stdint.h>

/* Which protocol a connection runs, decided per plug.
 *
 * A car that sends the iAP2 detect gets it back and runs iAP2. iAP2 stalls
 * at a missed deadline, or when the car resets USB or starts over during iAP2
 * twice, or when it stops reading. Then the detect goes unanswered for the
 * rest of the plug and USB reconnects.
 * iAP2 that was up for ten seconds works with this car. When it stalls later,
 * USB reconnects and the next detect gets iAP2 again. Two reconnects without
 * ten good seconds after them end in iAP1.
 * The car falls back to iAP1 on Apple's code. A connection without an iAP
 * message for twenty seconds failed; a detect, a link packet or an iAP1 message
 * later still connects. An interface back within three seconds of
 * the last, or after the reconnect, belongs to the same plug. After iAP2 that
 * did not come up, the plug lasts another minute with the cable in, and a
 * fallback lasts until the cable is out.
 *
 * Plain logic over times and flags, for the accessory task and the tests. */

enum route {
    ROUTE_IDLE,    /* no interface */
    ROUTE_WAITING, /* the interface is up, no protocol yet */
    ROUTE_IAP2,    /* the detect was answered */
    ROUTE_IAP2_UP, /* the car identified itself */
    ROUTE_IAP1,    /* Apple's iAP received messages */
    ROUTE_FAILED,
};

enum route_why {
    WHY_NONE,
    WHY_NO_SYN,
    WHY_NO_AUTHENTICATION,
    WHY_NO_IDENTIFICATION,
    WHY_LINK_RETRIES,
    WHY_USB_RESETS,
    WHY_NO_MESSAGES,
    WHY_DETECTS,
    WHY_BLOCKED,
    WHY_DEAF,
    WHY_NO_MEMORY,
};

/* What the caller does after a call, as bits. */
enum route_action {
    ACT_CLAIM_TX = 1u << 0,   /* drops Apple's iAP sends */
    ACT_RELEASE_TX = 1u << 1, /* lets Apple's iAP sends through */
    ACT_RESET = 1u << 2,      /* resets the link and the session */
    ACT_RECONNECT = 1u << 3,  /* reconnects USB */
    ACT_FAILED = 1u << 4,     /* logs the failure and shows the dialog */
    ACT_ANSWER = 1u << 5,     /* answers the detect */
    ACT_MEDIA = 1u << 6,      /* drops the media requests of the lost link */
};

enum {
    ROUTE_SYN_MS = 3000,
    ROUTE_AUTHENTICATION_MS = 5000,
    ROUTE_IDENTIFICATION_MS = 10000,
    ROUTE_SILENT_MS = 20000, /* a 2023 Ram 1500 took 16.2 s to its detect */
    ROUTE_SAME_PLUG_US = 3000000,
    ROUTE_FAILED_PLUG_US = 60000000, /* the car's next try after a failed iAP2 */
    ROUTE_RECONNECT_US = 30000000, /* a head unit can take long to enumerate again */
    ROUTE_ATTEMPTS = 2,
    ROUTE_WORKS_MS = 10000,
};

/* The link's state at a tick. */
struct route_link {
    uint8_t up, authenticated, identified, exhausted, deaf;
    uint32_t heard_ms; /* the last sign that the car hears the iPod */
};

struct route_state {
    uint8_t route;
    uint8_t fallback;     /* the detect goes unanswered on this plug */
    uint8_t attempts;     /* iAP2 connections the car ended while iAP2 was not up */
    uint8_t works;        /* iAP2 was up for ROUTE_WORKS_MS on this plug */
    uint8_t recoveries;   /* reconnects for iAP2 since then */
    uint8_t reconnect_due; /* USB is about to reconnect: the car's packets start nothing */
    uint8_t restarts;     /* detects after the link was up, before it identified */
    uint8_t reconnecting; /* the next interface follows a reconnect */
    uint8_t started, link_up, authenticated, exhausted, link_resets;
    uint8_t stall;        /* enum route_why: why iAP2 stalled on this plug */
    uint8_t failure;      /* enum route_why: why the connection failed */
    uint8_t new_plug;     /* the last route_active started a plug */
    uint8_t detect_due;   /* the next tick stamps detect_ms */
    uint32_t inactive_us, reconnect_us;
    uint32_t ended_us; /* the last connection ended */
    uint32_t started_ms, detect_ms, link_up_ms, up_ms;
    uint32_t passed;      /* Apple's message count at the start */
};

void route_init(struct route_state *r);

/* The interface went up at `us`; `passed` is Apple's message count. */
uint32_t route_active(struct route_state *r, uint32_t us, uint32_t passed);
uint32_t route_inactive(struct route_state *r, uint32_t us);

/* After route_active, without memory for iAP2: the plug gets iAP1. */
void route_no_memory(struct route_state *r);

/* The reconnect started at `us`, or failed to. */
void route_reconnecting(struct route_state *r, uint32_t us, int started);

/* The detect arrived, or the first link packet without one. The next tick
 * starts the deadlines. */
uint32_t route_detect(struct route_state *r);
uint32_t route_link_packet(struct route_state *r);

/* UI task, any time: with the cable out, an unplug older than the same-plug
 * window is forgotten, so the microsecond clock's wrap cannot join two plugs.
 * After a reconnect that window is ROUTE_RECONNECT_US.
 * With the cable in, a plug where iAP2 failed goes on. */
void route_idle(struct route_state *r, uint32_t us, int cable);

/* UI task: the car did not read what the iPod sent, and USB reconnects. The
 * protocol after it follows the rule for stalls. */
void route_blocked(struct route_state *r);

/* The English text of a reason, for the log. */
const char *route_why_text(uint8_t why);

/* A tick at `ms`: the link's state and Apple's message count. */
uint32_t route_tick(struct route_state *r, uint32_t ms, const struct route_link *link,
                    uint32_t passed);

#endif
