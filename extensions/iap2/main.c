/* SPDX-License-Identifier: GPL-3.0-only */

/* iAP2 for accessories on the USB cable, beside Apple's iAP1: car stereos,
 * home receivers and docks.
 *
 * The accessory session claims the iAP2 detect and iAP2 link packets.
 * Apple's iAP keeps everything else. route.c picks the protocol of each
 * connection; this file carries out its actions.
 *
 * The link and the session run on the accessory task: messages, sends and
 * the 20 ms tick. Player, library, audio, the log and the dialog run on a
 * 50 ms UI timer. An event of the accessory or a USB request starts the timer
 * through rv_ui_post. It stops QUIET_US after the last of them, once the
 * interface is down and the USB requests are logged.
 *
 * What only a connection needs is on the heap from the interface's first event
 * until that timer stops: `struct live` and the trace. A plug without the
 * memory for it gets iAP1. */

#include "link.h"
#include "media.h"
#include "osos-2.0.5.h"
#include "rates.h"
#include "requests.h"
#include "route.h"
#include "rv_accessory.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "session.h"
#include "trace.h"

enum {
    KEY_QUIET = 1, /* the dialog's second button */
    POLL_MS = 50,
    OPEN_RETRY_MS = 5000,
    OPEN_RETRIES = 12,
    LOG_LINE = 160,
    LOG_FLUSH_BYTES = 2048,
    QUIET_US = 5000000,
    BLOCKED_US = 5000000, /* a send the car leaves unread */
    USB_ROLE = 1, /* the USB role manager's role of the USB device task */
    /* Sends after these may wait: a parked car reads nothing. */
    OPENING_MS = 20000,
    IDENTIFIED_MS = 3000,
};

static const uint8_t detect[IAP2_PROBE_LEN] = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10};

static rv_extension_handle self;
static struct rv_accessory *accessory;
static struct rv_timer *poll_timer, *open_timer;
static int open_result, open_logged;

/* What an iAP2 connection ran with, for the log when it ends. */
struct report {
    struct iap2_session_summary session;
    struct rv_accessory_status usb;
    uint16_t window, retransmits, max_cacks;
    uint32_t packet_bytes, rto_ms, cack_ms, handshakes, gaps;
    uint8_t control_session, file_session;
    uint8_t link_lost; /* `lost` holds how */
    struct iap2_link_lost lost;
};

/* What a connection needs. The accessory task makes it, the poll frees it after
 * the plug. */
struct live {
    /* Accessory task. */
    struct iap2_link link;
    struct iap2_session session;
    struct media *media;
    /* Shared under rv_irq_save. */
    struct iap2_session_summary summary;
    struct report ended;
    /* The names the accessory sent on this plug, kept past a stall. */
    char names[3][32];
    /* The poll's copies. */
    struct iap2_session_summary polled;
    struct report report;
    char polled_names[3][32];
};

/* Changed under rv_irq_save: the accessory task sets it, the poll clears it
 * while no callback runs. */
static struct live *live;
static volatile uint8_t calling; /* a callback runs */
/* The iPod's name, battery and rate as the last connection told them. The next
 * one starts with them until the poll reads new ones. Shared under rv_irq_save. */
static uint8_t last_media[offsetof(struct iap2_media_state, has_track)];
static uint8_t last_media_kept;

/* Accessory task. */
static uint32_t now_ms, token;
static uint8_t sending;
/* The first OPENING_MS of iAP2, up to IDENTIFIED_MS after the car identified
 * or the start of USB audio. */
static enum { OPENING_OVER, OPENING_DUE, OPENING, OPENING_IDENTIFIED } opening;
static uint32_t opening_ms;

/* Shared under rv_irq_save. */
static struct route_state state;
static uint8_t reconnect_wanted, plug_reported;
static uint8_t send_watched; /* a send of the opening is on its way since send_us */
static uint32_t send_us;
static uint32_t connection;
static uint8_t ended_pending;
static uint8_t awake; /* the drain waits on the UI task or the poll timer runs */
static uint8_t woke;  /* an event, a tick or a USB request came since the last poll */

/* UI task. */
static uint8_t audio_on, logged_route, usb_restarting;
static uint8_t reached; /* this plug ran iAP2 or iAP1, or log_route told why not */
static uint32_t logged_connection;
static uint8_t rate_set; /* rates.h; pick_rate reads it on the player's task */
static uint8_t car_rate; /* the one rate of a car that stays at its own */
static struct rates_watch rates_apart;
static uint32_t rates_connection;
static uint32_t busy_us; /* the last poll with the cable in or a new request */
static uint32_t seen_requests;
static uint32_t woken_us; /* the last poll that found `woke` set */

_Static_assert((uint32_t)QUIET_US > (uint32_t)ROUTE_SAME_PLUG_US,
               "the poll outlives the same-plug window");

static void drain(void *arg);

/* The accessory task and the USB task: starts the UI task's poll. With the
 * poll running it only marks the time. */
static void wake(void)
{
    if (!accessory)
        return;
    uint32_t irq = rv_irq_save();
    int post = !awake;
    awake = woke = 1;
    rv_irq_restore(irq);
    if (post && rv_ui_post(self, drain, NULL) != RV_OK) {
        /* The queue was full. The next event posts again. */
        irq = rv_irq_save();
        awake = 0;
        rv_irq_restore(irq);
    }
}

static uint32_t clock_us(void)
{
    return Clock_GetMicroseconds();
}

/* Around each callback: `live` stays while one runs. */
static struct live *enter(void)
{
    uint32_t irq = rv_irq_save();
    calling = 1;
    struct live *l = live;
    rv_irq_restore(irq);
    return l;
}

static void leave(void)
{
    calling = 0;
}

/* Accessory task: what the connection needs, made at the interface's first
 * event. */
static struct live *open_live(void)
{
    if (live)
        return live;
    trace_open(self);
    struct live *l = rv_alloc(self, sizeof *l);
    if (!l)
        return NULL;
    struct iap2_session_ops ops;
    l->media = media_open(self, &ops);
    if (!l->media) {
        rv_free(self, l);
        return NULL;
    }
    iap2_link_init(&l->link, RV_ACCESSORY_MESSAGE_BYTES);
    iap2_session_init(&l->session, &l->link, &ops);
    uint32_t irq = rv_irq_save();
    if (last_media_kept)
        memcpy(&l->session.media, last_media, sizeof last_media);
    live = l;
    rv_irq_restore(irq);
    return l;
}

/* UI task, with the poll's timer stopped. The session let go of its buffers
 * when the interface went down. */
static void close_live(struct live *l, void *trace)
{
    if (l) {
        media_free(l->media);
        rv_free(self, l);
    }
    if (trace)
        rv_free(self, trace);
}

static uint32_t passed_messages(void)
{
    struct rv_accessory_status status = {.struct_size = sizeof status};
    rv_accessory_status(self, accessory, &status);
    return status.passed;
}

/* The first bytes of a message the link rejected. */
static void trace_bad(const uint8_t *data, uint32_t bytes)
{
    uint8_t head[4] = {0};
    for (uint32_t i = 0; i < bytes && i < sizeof head; i++)
        head[i] = data[i];
    trace_add(TRACE_BAD, (uint16_t)bytes, head);
}

/* Link packets until the car identifies, and control messages; file
 * transfers stay out, so the ring keeps the handshake. */
static void trace_packet(enum trace_kind kind, const uint8_t *p, size_t bytes)
{
    if (bytes < IAP2_HEADER_LEN || (p[7] && p[7] == live->link.file_session))
        return;
    uint32_t irq = rv_irq_save();
    int up = state.route == ROUTE_IAP2_UP;
    rv_irq_restore(irq);
    if (!up)
        trace_add(kind, (uint16_t)bytes, p + 4);
    if (bytes > IAP2_HEADER_LEN + 1 && p[7] && p[7] == live->link.control_session)
        trace_messages(kind == TRACE_RX ? TRACE_MESSAGE_RX : TRACE_MESSAGE_TX,
                       p + IAP2_HEADER_LEN, bytes - IAP2_HEADER_LEN - 1);
}

/* Starts the link's next frame once the last one went. */
static void pump(struct live *l)
{
    while (!sending) {
        const uint8_t *frame = NULL;
        size_t bytes = 0;
        if (iap2_link_peek_tx(&l->link, &frame, &bytes) != IAP2_STATUS_OK || !frame || !bytes)
            return;
        int result = rv_accessory_send(self, accessory, frame, (uint32_t)bytes, ++token);
        if (result == RV_NOT_READY)
            return;
        if (result != RV_OK) {
            iap2_link_finish_tx(&l->link, false);
            return;
        }
        sending = 1;
        if (l->session.summary.audio_active)
            opening = OPENING_OVER;
        uint32_t irq = rv_irq_save();
        send_us = clock_us();
        send_watched = opening != OPENING_OVER;
        rv_irq_restore(irq);
        trace_packet(TRACE_TX, frame, bytes);
    }
}

/* Carries out route actions on the accessory task. `before` is the route
 * before the call that returned them. */
static void act(struct live *l, uint32_t actions, uint8_t before)
{
    if (l && (actions & ACT_RESET)) {
        iap2_link_disconnect(&l->link);
        iap2_session_reset(&l->session);
        iap2_session_mark_media_pending(&l->session);
        media_disconnect(l->media);
    }
    if (l && (actions & ACT_MEDIA))
        media_disconnect(l->media);
    if (actions & ACT_RELEASE_TX)
        rv_accessory_tx_claim(self, accessory, 0);
    if (actions & ACT_CLAIM_TX) {
        rv_accessory_tx_claim(self, accessory, 1);
        opening = OPENING_DUE; /* the next tick stamps it */
    }
    uint32_t irq = rv_irq_save();
    uint8_t after = state.route, stall = state.stall, failure = state.failure;
    uint8_t again = !state.fallback;
    if (actions & ACT_RECONNECT)
        reconnect_wanted = 1;
    rv_irq_restore(irq);
    if (actions & ACT_RECONNECT)
        trace_add(TRACE_STALL, stall, (const uint8_t[4]){again});
    if (actions & ACT_FAILED)
        trace_add(TRACE_FAILED, failure, NULL);
    else if (after != before && (after == ROUTE_IAP2_UP || after == ROUTE_IAP1))
        trace_add(TRACE_ROUTE, after, NULL);
}

/* Accessory task, before the session forgets the connection. The UI task gets
 * the report of a lost link at the end of the tick, with the reconnect. */
static void take_report(struct live *l, int link_lost)
{
    struct report r = {
        .session = l->session.summary,
        .window = l->link.window,
        .retransmits = (uint16_t)(l->link.max_sends ? l->link.max_sends - 1 : 0),
        .max_cacks = l->link.max_cacks,
        .packet_bytes = (uint32_t)l->link.peer_max,
        .rto_ms = l->link.rto_ms,
        .cack_ms = l->link.cack_ms,
        .handshakes = l->link.handshakes,
        .gaps = l->link.rx_gaps,
        .control_session = l->link.control_session,
        .file_session = l->link.file_session,
        .link_lost = (uint8_t)link_lost,
        .lost = l->link.lost,
        .usb.struct_size = sizeof r.usb,
    };
    rv_accessory_status(self, accessory, &r.usb);
    uint32_t irq = rv_irq_save();
    l->ended = r;
    ended_pending = !link_lost;
    rv_irq_restore(irq);
}

static void on_event(void *arg, enum rv_accessory_event event, uint32_t value)
{
    (void)arg;
    struct live *l = enter();
    /* The clock is read under the lock: poll moves the state's times on. */
    if (event == RV_ACCESSORY_EVENT_ACTIVE) {
        l = open_live();
        uint32_t passed = passed_messages();
        uint32_t irq = rv_irq_save();
        uint32_t actions = route_active(&state, clock_us(), passed);
        int new_plug = state.new_plug;
        if (!l)
            route_no_memory(&state);
        if (new_plug) {
            plug_reported = 0;
            if (l)
                memset(l->names, 0, sizeof l->names);
        }
        connection++;
        rv_irq_restore(irq);
        if (new_plug)
            trace_clear();
        trace_add(TRACE_ACTIVE, (uint16_t)value, NULL);
        act(l, actions, ROUTE_IDLE);
    } else {
        uint32_t irq = rv_irq_save();
        uint8_t before = state.route;
        uint32_t actions = route_inactive(&state, clock_us());
        reconnect_wanted = 0;
        rv_irq_restore(irq);
        if (l && (before == ROUTE_IAP2 || before == ROUTE_IAP2_UP))
            take_report(l, 0);
        trace_add(TRACE_INACTIVE, 0, NULL);
        act(l, actions, before);
    }
    wake();
    leave();
}

/* A route call under the lock, its actions carried out. */
static uint32_t routed(struct live *l, uint32_t (*fn)(struct route_state *))
{
    uint32_t irq = rv_irq_save();
    uint8_t before = state.route;
    uint32_t actions = fn(&state);
    rv_irq_restore(irq);
    act(l, actions, before);
    return actions;
}

static void receive(struct live *l, const uint8_t *data, uint32_t bytes)
{
    if (bytes >= IAP2_PROBE_LEN && !memcmp(data, detect, IAP2_PROBE_LEN)) {
        uint32_t actions = routed(l, route_detect);
        trace_add(TRACE_DETECT, (actions & ACT_ANSWER) != 0, NULL);
        if (l && (actions & ACT_ANSWER)) {
            iap2_link_handle_probe(&l->link);
            pump(l);
        }
        return;
    }
    /* A link packet: FF 5A, length, control, seq, ack, session, checksum. */
    size_t len = bytes >= 4 ? (size_t)data[2] << 8 | data[3] : 0;
    if (len < IAP2_HEADER_LEN || len > bytes || !(routed(l, route_link_packet) & ACT_ANSWER) ||
        !l) {
        trace_bad(data, bytes);
        return;
    }
    trace_packet(TRACE_RX, data, len);
    struct iap2_link_rx_result rx;
    memset(&rx, 0, sizeof rx);
    if (iap2_link_receive_packet(&l->link, data, len, &rx) != IAP2_STATUS_OK) {
        trace_bad(data + 4, (uint32_t)len - 4);
    } else if (rx.has_payload) {
        iap2_session_rx_payload(&l->session, rx.session, rx.payload, rx.payload_len, now_ms);
    } else if (l->link.state == IAP2_LINK_STATE_DOWN) {
        iap2_session_reset(&l->session);
        iap2_session_mark_media_pending(&l->session);
    }
    pump(l);
}

static void on_received(void *arg, const uint8_t *data, uint32_t bytes)
{
    (void)arg;
    receive(enter(), data, bytes);
    leave();
}

static void on_sent(void *arg, uint32_t sent_token, int result)
{
    (void)arg;
    struct live *l = enter();
    if (sending && sent_token == token) {
        sending = 0;
        send_watched = 0;
        if (l)
            iap2_link_finish_tx(&l->link, result == RV_OK);
        /* A failed send waits for the next tick. */
        if (l && result == RV_OK)
            pump(l);
    }
    leave();
}

static void on_tick(void *arg, uint32_t ms)
{
    (void)arg;
    struct live *l = enter();
    now_ms = ms;
    if (opening == OPENING_DUE) {
        opening = OPENING;
        opening_ms = ms;
    } else if (opening == OPENING && l && l->session.identified) {
        opening = OPENING_IDENTIFIED;
        opening_ms = ms;
    } else if (opening != OPENING_OVER &&
               ms - opening_ms > (opening == OPENING ? OPENING_MS : IDENTIFIED_MS)) {
        opening = OPENING_OVER;
    }
    uint32_t irq = rv_irq_save();
    uint8_t route = state.route;
    uint32_t c = connection;
    rv_irq_restore(irq);
    int lost = 0;
    if (l && (route == ROUTE_IAP2 || route == ROUTE_IAP2_UP)) {
        int up = l->link.link_up;
        iap2_link_tick(&l->link, ms);
        if (up && !l->link.link_up)
            take_report(l, lost = 1);
        media_feed(l->media, &l->session, c);
        iap2_session_tick(&l->session, ms);
    }
    struct route_link r = {0};
    if (l)
        r = (struct route_link){l->link.link_up, l->session.authenticated, l->session.identified,
                                l->link.timeout_exhausted, l->link.deaf, l->link.heard_ms};
    uint32_t passed = passed_messages();
    irq = rv_irq_save();
    uint32_t actions = route_tick(&state, ms, &r, passed);
    if (l) {
        l->summary = l->session.summary;
        if (l->summary.car_name[0] || l->summary.car_model[0]) {
            memcpy(l->names[0], l->summary.car_manufacturer, sizeof l->names[0]);
            memcpy(l->names[1], l->summary.car_model, sizeof l->names[1]);
            memcpy(l->names[2], l->summary.car_name, sizeof l->names[2]);
        }
    }
    rv_irq_restore(irq);
    act(l, actions, route);
    if (lost) {
        irq = rv_irq_save();
        ended_pending = 1;
        rv_irq_restore(irq);
    }
    if (l)
        pump(l);
    wake();
    leave();
}

static const struct rv_accessory_callbacks callbacks = {
    .struct_size = sizeof callbacks,
    .event = on_event,
    .received = on_received,
    .sent = on_sent,
    .tick = on_tick,
};

/* iPod identity and descriptors, which a computer syncs with; USB 2.10 with
 * BOS for the cars that ask for it; vendor request 0x53 answered with four
 * zero bytes, as UConnect head units expect. UConnect asks after it selected
 * the disk configuration, and takes the HID one only when no disk is offered. */
static const struct rv_accessory_config config = {
    .struct_size = sizeof config,
    .transport = RV_ACCESSORY_TRANSPORT_USB_HID,
    .identity = RV_ACCESSORY_IDENTITY_IPOD,
    .flags = RV_ACCESSORY_FLAG_USB_210 | RV_ACCESSORY_FLAG_SWITCH_ON_VENDOR,
    .vendor_count = 1,
    .claims =
        {
            {.length = IAP2_PROBE_LEN,
             .prefix = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10},
             .mask = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}},
            {.length = 2, .prefix = {IAP2_SOP1, IAP2_SOP2}, .mask = {0xff, 0xff}},
        },
    .vendor = {{.request = 0x53, .length = 4}},
};

/* ---- UI task ---- */

/* The trace clock and the time of day, read together. */
struct log_clock {
    uint32_t now, day_ms;
};

static struct log_clock log_clock(void)
{
    uint32_t clock[6];
    GameSystem_GetDateTime(clock);
    return (struct log_clock){clock_us() / 1000,
                              ((clock[2] * 60 + clock[1]) * 60 + clock[0]) * 1000};
}

/* The requests the host started the plug with. Those that come in while the
 * log goes to the disk start a new list. */
static void log_requests(void)
{
    char stamp[16], line[LOG_LINE];
    struct log_clock t = log_clock();
    /* One step: each request taken has its time of day. */
    uint32_t irq = rv_irq_save();
    requests_date(t.now, t.day_ms);
    uint32_t count;
    struct request_list *taken = requests_take(&count);
    rv_irq_restore(irq);
    uint32_t kept = taken ? taken->kept : 0;
    for (uint32_t i = 0; i < kept; i++) {
        trace_stamp(0, stamp, sizeof stamp, 0, taken->requests[i].day_ms);
        requests_format(&taken->requests[i], line, sizeof line);
        if (rv_log_debug(self, "%s %s", stamp, line) >= LOG_FLUSH_BYTES)
            rv_log_flush(self);
    }
    if (count > kept)
        rv_log_debug(self, "[%lu more USB requests]", (unsigned long)(count - kept));
    if (taken)
        rv_free(self, taken);
}

/* The connection's trace, in parts the log buffer holds. */
static void log_trace(void)
{
    struct trace_entry e;
    char line[LOG_LINE];
    struct log_clock t = log_clock();
    for (uint32_t seq = trace_first(); trace_get(&seq, &e);) {
        trace_format(&e, line, sizeof line, t.now, t.day_ms);
        if (rv_log_debug(self, "%s", line) >= LOG_FLUSH_BYTES)
            rv_log_flush(self);
    }
}

static const char *yes_no(int on)
{
    return on ? "yes" : "no";
}

/* The end of an iAP2 connection: what the accessory and the iPod agreed on
 * and did, then the trace. */
static void log_report(const struct report *r)
{
    const struct iap2_session_summary *s = &r->session;
    rv_log_info(self, "iAP2 connection ended");
    if (s->car_name[0] || s->car_model[0])
        rv_log_info(self, "Accessory: %s %s (%s), firmware %s, hardware %s", s->car_manufacturer,
                    s->car_model, s->car_name, s->car_firmware, s->car_hardware);
    rv_log_info(self,
                "Link: window %u, packets up to %lu bytes, retransmit after %lu ms up to %u "
                "times, ACK after %lu ms or %u packets, sessions %u and %u, %lu handshakes, "
                "%lu lost packets skipped",
                r->window, r->packet_bytes, r->rto_ms, r->retransmits, r->cack_ms, r->max_cacks,
                r->control_session, r->file_session, r->handshakes, r->gaps);
    if (r->link_lost)
        rv_log_warn(self,
                    "Link lost: %s. The car acknowledged packet %u of %u, %u wait, the oldest went "
                    "out %u times in %lu ms. The car's last packet is %u, %lu packets came again",
                    r->lost.deaf ? "the car hears nothing" : "the retries ran out", r->lost.acked,
                    r->lost.sent, r->lost.waiting, r->lost.sends,
                    (unsigned long)r->lost.silent_ms, r->lost.heard,
                    (unsigned long)r->lost.resent);
    rv_log_info(self,
                "Session: authenticated %s, identified %s, %lu messages in, %lu out, last in "
                "%04x, last out %04x, %u mA offered",
                yes_no(s->authenticated), yes_no(s->identified), s->rx_messages, s->tx_messages,
                s->last_rx_msg_id, s->last_tx_msg_id, s->car_current_ma);
    rv_log_info(self,
                "Now Playing %s, fields %08lx and %08lx; library %08lx, %lu of %lu songs and "
                "%u of %u playlists sent; %lu covers sent",
                yes_no(s->now_playing_active), s->media_mask, s->playback_mask, s->library_mask,
                s->lib_tracks_sent, s->lib_tracks_total, s->lib_playlists_sent,
                s->lib_playlists_total, s->artwork_transfers);
    rv_log_info(self,
                "Controls: %u buttons, %u play requests, %u of them held back, last %04x",
                s->hid_control_count, s->play_cmd_count, s->play_cmd_suppressed,
                s->last_play_cmd_id);
    rv_log_info(self,
                "Audio: on %s, announced %lu Hz, iPod %lu Hz, car %lu Hz, car streaming %s, "
                "high speed %s",
                yes_no(s->audio_active), s->audio_rate, r->usb.sample_rate, r->usb.host_rate,
                yes_no(r->usb.streaming), yes_no(r->usb.high_speed));
    rv_log_info(self,
                "USB: %lu messages in, %lu dropped, %lu sent, %lu failed, %lu to Apple's iAP",
                r->usb.received, r->usb.dropped, r->usb.sent, r->usb.failed, r->usb.passed);
}

/* names: manufacturer, model and name. */
static void log_car(const char (*names)[32])
{
    if (names[2][0] || names[1][0])
        rv_log_info(self, "Accessory: %s %s (%s)", names[0], names[1], names[2]);
}

/* The rates the accessory listed. */
static void log_rates(void)
{
    rv_log_info(self, "Audio rates: %s%s%s%s", rate_set & RATE_32000 ? "32 " : "",
                rate_set & RATE_44100 ? "44.1 " : "", rate_set & RATE_48000 ? "48 " : "",
                rate_set ? "kHz" : "not listed");
}

static void log_route(uint8_t route, uint8_t stall, uint8_t failure, const char (*names)[32])
{
    if (route == ROUTE_IAP2_UP) {
        rv_log_info(self, "iAP2");
        log_car(names);
        log_rates();
    } else if (route == ROUTE_IAP1 && stall == WHY_NONE) {
        rv_log_info(self, "iAP1");
    } else if (route == ROUTE_IAP1) {
        if (stall == WHY_NO_MEMORY)
            rv_log_warn(self, "iAP1: %s", route_why_text(stall));
        else
            rv_log_warn(self, "iAP1 after iAP2 stalled: %s", route_why_text(stall));
        log_car(names);
        log_requests();
        log_trace();
    } else {
        rv_log_error(self, "The accessory stayed silent: %s", route_why_text(failure));
        if (stall == WHY_NO_MEMORY)
            rv_log_error(self, "%s", route_why_text(stall));
        else if (stall != WHY_NONE)
            rv_log_error(self, "iAP2 stalled before: %s", route_why_text(stall));
        log_car(names);
        log_requests();
        log_trace();
    }
    rv_log_flush(self);
}

/* The iPod owns its disk. In disk mode the computer does. */
static int disk_is_ours(void)
{
    return App && !RV_FIELD(App, App_in_disk_mode, uint8_t) &&
           RV_FIELD(App, App_disk_mode_state, uint8_t) == DiskModeState_Idle &&
           RV_FIELD(StorageArbiter_Get(), StorageArbiter_owner, void *) == (void *)DiskClient;
}

/* The requests of a plug without iAP go to the log QUIET_US after the cable
 * came out and the last request arrived: the write holds the UI task while the
 * disk spins up, and a car may connect again at once. The first requests of a
 * plug come before the iPod reports power. */
static void follow_requests(uint8_t route)
{
    reached |= route == ROUTE_IAP2_UP || route == ROUTE_IAP1 || route == ROUTE_FAILED;
    uint32_t now = clock_us(), count = requests_count();
    int new = count != seen_requests;
    seen_requests = count;
    if (new && count) {
        struct log_clock t = log_clock();
        requests_date(t.now, t.day_ms);
    }
    if (Power_IsExternalPowerConnected() || !disk_is_ours()) {
        busy_us = now;
        return;
    }
    if (new)
        busy_us = now;
    if (reached) {
        requests_clear();
        reached = 0;
        return;
    }
    if (!count || now - busy_us < QUIET_US)
        return;
    rv_log_info(self, "Unplugged before iAP was up, as after a computer. USB requests:");
    log_requests();
    rv_log_flush(self);
}

/* Player task: Apple's choice of the rate a track plays at, 0 while digital
 * audio is off. The player resamples to the answer. */
static uint32_t pick_rate(void *output, uint32_t rate, const void *next)
{
    uint32_t chosen = rv_hook_next(next, (uint32_t)output, rate, 0, 0, 0, 0);
    return chosen ? rates_pick(rate_set, chosen) : 0;
}

/* Opening digital audio changes the output device on the UI task, and a track
 * of another rate restarts the output on the player's task. A restart that
 * began on the device the UI task has just stopped would wait for it until
 * digital audio closes, so one waits for the other here. */
static uint32_t output_lock[2];

static uint32_t set_output_rate(void *mixer, uint32_t *rate, const void *next)
{
    Lock_Acquire(output_lock);
    uint32_t result = rv_hook_next(next, (uint32_t)mixer, (uint32_t)rate, 0, 0, 0, 0);
    Lock_Release(output_lock);
    return result;
}

static uint32_t set_output_route(void *mixer, uint32_t route, const void *next)
{
    Lock_Acquire(output_lock);
    uint32_t result = rv_hook_next(next, (uint32_t)mixer, route, 0, 0, 0, 0);
    Lock_Release(output_lock);
    return result;
}

/* The rates of connection `c`: those the car listed, or the one it stays at. */
static void follow_rates(uint32_t c, uint8_t listed)
{
    if (c != rates_connection) {
        rates_connection = c;
        car_rate = 0;
        memset(&rates_apart, 0, sizeof rates_apart);
    }
    rate_set = car_rate ? car_rate : listed;
}

/* A song that stands still because the car streams at another rate goes on
 * once digital audio opens again at the car's rate. 1 when it has to. */
static int car_stays(const struct rv_accessory_status *status, uint32_t announced)
{
    static uint32_t logged[3];
    uint32_t seen[3] = {status->sample_rate, status->host_rate, status->streaming};
    if (memcmp(seen, logged, sizeof seen)) {
        memcpy(logged, seen, sizeof logged);
        rv_log_info(self, "Audio: iPod %lu Hz, car %lu Hz, car streaming %s",
                    (unsigned long)seen[0], (unsigned long)seen[1], yes_no(status->streaming));
    }
    uint8_t stays = rates_watch(&rates_apart, clock_us(), status->streaming,
                                announced, status->sample_rate, status->host_rate);
    if (!stays)
        return 0;
    car_rate = rate_set = stays;
    rv_log_warn(self, "The car stays at %lu Hz: the iPod plays at its rate",
                (unsigned long)status->host_rate);
    return 1;
}

static void follow_audio(struct live *l, uint32_t announced, int ready)
{
    struct rv_accessory_status status = {.struct_size = sizeof status};
    rv_accessory_status(self, accessory, &status);
    uint32_t rate = 0;
    int on = status.active && l && media_audio_wanted(l->media, &rate);
    if (!on || !audio_on)
        rates_apart.apart = 0; /* the car's time starts with the playback */
    else if (car_stays(&status, announced))
        on = 0; /* the next poll opens it again */
    if (on == audio_on || (on && !ready))
        return;
    /* Apple's player sets the rate of each track's playback once audio is on;
     * the rate here only starts it. */
    rate = rate == 48000 ? 48000 : 44100;
    if (rv_accessory_audio_set(self, accessory, on, rate) == RV_OK || !on)
        audio_on = (uint8_t)on;
}

/* The role manager leaves the USB role when the cable goes, and keeps it
 * while a car has reset USB. Power_IsExternalPowerConnected read 0 then in the
 * emulator. */
static int cable_in(void)
{
    return USBRoleManager_instance && USBRoleManager_GetRole(USBRoleManager_instance) == USB_ROLE;
}

static void poll(void *arg)
{
    (void)arg;
    static const char unnamed[3][32];
    int cable = cable_in();
    /* A log write in disk mode fails, and the log then stays off until the
     * next start. The report waits for the disk. The route is logged once the
     * disk is back, if the connection still stands. */
    int ours = disk_is_ours();
    uint32_t irq = rv_irq_save();
    uint8_t route = state.route, stall = state.stall, failure = state.failure;
    /* The accessory may have disconnected or answered since the last tick. */
    uint8_t reconnect = reconnect_wanted && route == ROUTE_WAITING;
    uint8_t show = route == ROUTE_FAILED && !plug_reported;
    uint32_t c = connection;
    uint8_t woken = woke;
    woke = 0;
    struct live *l = live;
    uint8_t report_due = l && ended_pending && ours;
    if (l) {
        l->polled = l->summary;
        memcpy(l->polled_names, l->names, sizeof l->names);
    }
    if (report_due) {
        l->report = l->ended;
        ended_pending = 0;
    }
    reconnect_wanted = 0;
    if (show)
        plug_reported = 1;
    uint32_t us = clock_us();
    route_idle(&state, us, cable);
    /* Apple's send waits for the car without a limit, and the accessory task
     * and its deadlines with it. */
    int blocked = send_watched && us - send_us > BLOCKED_US &&
                  (route == ROUTE_IAP2 || route == ROUTE_IAP2_UP);
    rv_irq_restore(irq);

    if (reconnect || blocked) {
        int started = rv_accessory_reconnect(self, accessory) == RV_OK;
        usb_restarting = (uint8_t)started;
        irq = rv_irq_save();
        route_reconnecting(&state, clock_us(), started);
        /* The core refuses without a USB session; the next poll asks again. */
        if (blocked && started) {
            send_watched = 0;
            route_blocked(&state);
        }
        uint8_t again = !state.fallback;
        rv_irq_restore(irq);
        if (blocked && started)
            trace_add(TRACE_STALL, WHY_BLOCKED, (const uint8_t[4]){again});
    }

    if (report_due) {
        log_report(&l->report);
        log_trace();
        rv_log_flush(self);
    }

    struct rv_accessory_status usb = {.struct_size = sizeof usb};
    rv_accessory_status(self, accessory, &usb);
    if (usb.restarting && !usb_restarting)
        rv_log_info(self, "Accessory asked for a phone: USB restarts without the disk");
    usb_restarting = usb.restarting;
    follow_rates(c, l && route == ROUTE_IAP2_UP ? l->polled.car_rates : 0);
    /* Library reload needs the UI task to finish. Switching the output route
     * here can block it waiting for DMA. Keep servicing disconnects and
     * leave pending audio and library requests for the first idle poll. */
    int active = route == ROUTE_IAP2_UP;
    int ready = active && ours;
    if (l && (!active || ready))
        media_poll(l->media, active, c, &l->polled, usb.audio ? usb.sample_rate : 0, rate_set);
    follow_audio(l, l ? l->polled.audio_rate : 0, ready);

    int settled = route == ROUTE_IAP2_UP || route == ROUTE_IAP1 || route == ROUTE_FAILED;
    if (settled && ours && (route != logged_route || c != logged_connection)) {
        log_route(route, stall, failure, l ? (const char (*)[32])l->polled_names : unnamed);
        logged_route = route;
        logged_connection = c;
    }
    follow_requests(route);
    /* The notice waits for a lock screen, a game or a video to end. */
    static uint8_t notice;
    if (show && !rv_setting_int_get(self, KEY_QUIET))
        notice = 1;
    if (route != ROUTE_FAILED)
        notice = 0;
    if (notice && !rv_ui_popup_should_wait() &&
        rv_ui_push(self, "failed", NULL) == RV_OK)
        notice = 0;

    uint32_t now = clock_us();
    if (woken)
        woken_us = now;
    /* `reached` holds the poll until follow_requests saw the cable come out. */
    int idle = route == ROUTE_IDLE && !usb.active && !usb.restarting && !requests_count() &&
               !reached && now - woken_us >= QUIET_US;
    /* An event after this lock posts the drain again. Without a timer each
     * event posts it. route_idle follows the cable while inactive_us is set. */
    irq = rv_irq_save();
    idle = idle && !woke && !state.inactive_us && !ended_pending && !calling;
    void *trace = NULL;
    if (idle || !poll_timer)
        awake = 0;
    if (idle) {
        if (l) {
            memcpy(last_media, &l->session.media, sizeof last_media);
            last_media_kept = 1;
        }
        live = NULL;
        trace = trace_take();
    }
    rv_irq_restore(irq);
    if (!idle)
        return;
    rv_timer_stop(self, &poll_timer);
    close_live(l, trace);
}

/* UI task, posted by wake: the first poll at once, the next ones on the timer. */
static void drain(void *arg)
{
    (void)arg;
    if (!accessory)
        return;
    if (!poll_timer)
        poll_timer = rv_timer_repeat(self, POLL_MS, poll, NULL);
    poll(NULL);
}

/* The USB request filters, on the USB task. */
static uint32_t on_usb_read(void *usb, uint32_t *length, const void *next)
{
    uint32_t answer = requests_on_read(usb, length, next);
    wake();
    return answer;
}

static uint32_t on_usb_no_data(void *usb, const void *next)
{
    uint32_t answer = requests_on_no_data(usb, next);
    wake();
    return answer;
}

/* The requests are kept while the Logging switch is on. */
static void setting_changed(uint16_t key)
{
    if (key == RV_SETTING_KEY_LOGGING || key == RV_SETTING_KEY_ALL)
        requests_record(rv_setting_int_get(self, RV_SETTING_KEY_LOGGING) != 0);
}

static const char *failed_detail(const struct rv_context *ctx)
{
    (void)ctx;
    return rv_setting_int_get(self, RV_SETTING_KEY_LOGGING)
               ? rv_text(self, RV_TEXT(failed, log))
               : NULL;
}

static int failed_chosen(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index == 1)
        rv_setting_int_set(self, KEY_QUIET, 1);
    return 1;
}

static const rv_text_id failed_buttons[] = {RV_TEXT(failed, close), RV_TEXT(failed, quiet)};

static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("failed", RV_TEXT(failed, title), RV_TEXT(failed, message),
                     RV_TEXT(failed, detail), failed_buttons, failed_chosen,
                     .dialog.detail_text = failed_detail),
};

static const struct rv_setting settings[] = {
    RV_SETTING_LOGGING(1),
    RV_SETTING_BOOL(KEY_QUIET, 0, 0),
};

/* Opens the session. The poll runs until the restart that open starts is over. */
static void open_session(void)
{
    open_result = rv_accessory_open(self, &config, &callbacks, NULL, &accessory);
    if (open_result != RV_OK)
        accessory = NULL;
    /* The restart that open starts is no request of the accessory. */
    usb_restarting = 1;
    wake();
}

/* Each result of a failed open goes to the log once. */
static void log_open(void)
{
    if (open_result == RV_OK || open_result == open_logged)
        return;
    rv_log_error(self, "The accessory session did not open: %d", open_result);
    rv_log_flush(self);
    open_logged = open_result;
}

static int open_may_work(void)
{
    return open_result == RV_NO_MEMORY || open_result == RV_CONFLICT ||
           open_result == RV_NOT_READY;
}

/* Runs while the session is closed, for a minute. Memory and a held site may come
 * free. Those opens run again. */
static void retry_open(void *arg)
{
    (void)arg;
    static unsigned tries;
    log_open();
    if (open_may_work()) {
        open_session();
        log_open();
    }
    if (!open_may_work() || ++tries == OPEN_RETRIES)
        rv_timer_stop(self, &open_timer);
}

static void unload(void)
{
    rv_timer_stop(self, &open_timer);
    rv_timer_stop(self, &poll_timer);
    if (accessory)
        rv_accessory_close(self, accessory);
    accessory = NULL;
    close_live(live, trace_take());
    live = NULL;
    requests_clear();
    Lock_Destroy(output_lock);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_USB_DispatchControlRead_call, on_usb_read),
    RV_HOOK_FILTER(RV_SITE_USB_DispatchNoDataRequest_call, on_usb_no_data),
    RV_HOOK_FILTER(RV_SITE_DigitalAudio_ChooseRate_slot, pick_rate),
    RV_HOOK_FILTER(RV_SITE_AudioMixer_SetOutputRate_literal, set_output_rate),
    RV_HOOK_FILTER(RV_SITE_AudioMixer_SetOutputRoute_literal, set_output_route),
};

RV_DESCRIPTOR(descriptor, RV_HOOKS(hooks), RV_SETTINGS(settings), RV_SCREENS(screens),
              .unload = unload, .setting_changed = setting_changed);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    Lock_Init(output_lock);
    requests_init(self);
    route_init(&state);
    open_session();
    if (open_result != RV_OK)
        open_timer = rv_timer_repeat(self, OPEN_RETRY_MS, retry_open, NULL);
    return &descriptor;
}
