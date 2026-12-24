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
 * 50 ms UI timer. */

#include "link.h"
#include "media.h"
#include "osos-2.0.5.h"
#include "route.h"
#include "rv_accessory.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "session.h"
#include "trace.h"

enum {
    KEY_QUIET = 1, /* the dialog's second button */
    POLL_MS = 50,
    LOG_LINE = 160,
    LOG_FLUSH_BYTES = 2048,
};

static const uint8_t detect[IAP2_PROBE_LEN] = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10};

static rv_extension_handle self;
static struct rv_accessory *accessory;
static struct rv_timer *poll_timer;

/* Accessory task. */
static struct iap2_link link;
static struct iap2_session session;
static uint32_t now_ms, token;
static uint8_t sending;

/* Shared under rv_irq_save. */
static struct route_state state;
static uint8_t reconnect_wanted, plug_reported;
static uint32_t connection;
static struct iap2_session_summary summary;

/* UI task. */
static uint8_t audio_on, logged_route;
static uint32_t audio_rate, logged_connection;

static uint32_t clock_us(void)
{
    return Clock_GetMicroseconds();
}

static uint32_t passed_messages(void)
{
    struct rv_accessory_status status;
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
    if (bytes < IAP2_HEADER_LEN || (p[7] && p[7] == link.file_session))
        return;
    uint32_t irq = rv_irq_save();
    int up = state.route == ROUTE_IAP2_UP;
    rv_irq_restore(irq);
    if (!up)
        trace_add(kind, (uint16_t)bytes, p + 4);
    if (bytes > IAP2_HEADER_LEN + 1 && p[7] && p[7] == link.control_session)
        trace_messages(kind == TRACE_RX ? TRACE_MESSAGE_RX : TRACE_MESSAGE_TX,
                       p + IAP2_HEADER_LEN, bytes - IAP2_HEADER_LEN - 1);
}

/* Starts the link's next frame once the last one went. */
static void pump(void)
{
    while (!sending) {
        const uint8_t *frame = NULL;
        size_t bytes = 0;
        if (iap2_link_peek_tx(&link, &frame, &bytes) != IAP2_STATUS_OK || !frame || !bytes)
            return;
        int result = rv_accessory_send(self, accessory, frame, (uint32_t)bytes, ++token);
        if (result == RV_CONFLICT)
            return;
        if (result != RV_OK) {
            iap2_link_finish_tx(&link, false);
            return;
        }
        sending = 1;
        trace_packet(TRACE_TX, frame, bytes);
    }
}

/* Carries out route actions on the accessory task. `before` is the route
 * before the call that returned them. */
static void act(uint32_t actions, uint8_t before)
{
    if (actions & ACT_RESET) {
        iap2_link_disconnect(&link);
        iap2_session_reset(&session);
        iap2_session_mark_media_pending(&session);
        media_disconnect();
    }
    if (actions & ACT_MEDIA)
        media_disconnect();
    if (actions & ACT_RELEASE_TX)
        rv_accessory_claim_tx(self, accessory, 0);
    if (actions & ACT_CLAIM_TX)
        rv_accessory_claim_tx(self, accessory, 1);
    uint32_t irq = rv_irq_save();
    uint8_t after = state.route, stall = state.stall, failure = state.failure;
    if (actions & ACT_RECONNECT)
        reconnect_wanted = 1;
    rv_irq_restore(irq);
    if (actions & ACT_RECONNECT)
        trace_add(TRACE_STALL, stall, NULL);
    if (actions & ACT_FAILED)
        trace_add(TRACE_FAILED, failure, NULL);
    else if (after != before && (after == ROUTE_IAP2_UP || after == ROUTE_IAP1))
        trace_add(TRACE_ROUTE, after, NULL);
}

static void on_event(void *arg, enum rv_accessory_event event, uint32_t value)
{
    (void)arg;
    uint32_t us = clock_us();
    if (event == RV_ACCESSORY_ACTIVE) {
        uint32_t passed = passed_messages();
        uint32_t irq = rv_irq_save();
        uint32_t actions = route_active(&state, us, passed);
        int new_plug = state.new_plug;
        if (new_plug)
            plug_reported = 0;
        connection++;
        rv_irq_restore(irq);
        if (new_plug)
            trace_clear();
        trace_add(TRACE_ACTIVE, (uint16_t)value, NULL);
        act(actions, ROUTE_IDLE);
    } else {
        uint32_t irq = rv_irq_save();
        uint8_t before = state.route;
        uint32_t actions = route_inactive(&state, us);
        reconnect_wanted = 0;
        rv_irq_restore(irq);
        trace_add(TRACE_INACTIVE, 0, NULL);
        act(actions, before);
    }
}

/* A route call under the lock, its actions carried out. */
static uint32_t routed(uint32_t (*fn)(struct route_state *))
{
    uint32_t irq = rv_irq_save();
    uint8_t before = state.route;
    uint32_t actions = fn(&state);
    rv_irq_restore(irq);
    act(actions, before);
    return actions;
}

static void on_received(void *arg, const uint8_t *data, uint32_t bytes)
{
    (void)arg;
    if (bytes >= IAP2_PROBE_LEN && !memcmp(data, detect, IAP2_PROBE_LEN)) {
        uint32_t actions = routed(route_detect);
        trace_add(TRACE_DETECT, (actions & ACT_ANSWER) != 0, NULL);
        if (actions & ACT_ANSWER) {
            iap2_link_handle_probe(&link);
            pump();
        }
        return;
    }
    /* A link packet: FF 5A, length, control, seq, ack, session, checksum. */
    size_t len = bytes >= 4 ? (size_t)data[2] << 8 | data[3] : 0;
    if (len < IAP2_HEADER_LEN || len > bytes || !(routed(route_link_packet) & ACT_ANSWER)) {
        trace_bad(data, bytes);
        return;
    }
    trace_packet(TRACE_RX, data, len);
    struct iap2_link_rx_result rx;
    memset(&rx, 0, sizeof rx);
    if (iap2_link_receive_packet(&link, data, len, &rx) != IAP2_STATUS_OK) {
        trace_bad(data + 4, (uint32_t)len - 4);
    } else if (rx.has_payload) {
        iap2_session_rx_payload(&session, rx.session, rx.payload, rx.payload_len, now_ms);
    } else if (link.state == IAP2_LINK_STATE_DOWN) {
        iap2_session_reset(&session);
        iap2_session_mark_media_pending(&session);
    }
    pump();
}

static void on_sent(void *arg, uint32_t sent_token, int result)
{
    (void)arg;
    if (!sending || sent_token != token)
        return;
    sending = 0;
    iap2_link_finish_tx(&link, result == RV_OK);
    /* A failed send waits for the next tick. */
    if (result == RV_OK)
        pump();
}

static void on_tick(void *arg, uint32_t ms)
{
    (void)arg;
    now_ms = ms;
    uint32_t irq = rv_irq_save();
    uint8_t route = state.route;
    uint32_t c = connection;
    rv_irq_restore(irq);
    if (route == ROUTE_IAP2 || route == ROUTE_IAP2_UP) {
        iap2_link_tick(&link, ms);
        media_feed(&session, c);
        iap2_session_tick(&session, ms);
    }
    struct route_link l = {link.link_up, session.authenticated, session.identified,
                           link.timeout_exhausted};
    uint32_t passed = passed_messages();
    irq = rv_irq_save();
    uint32_t actions = route_tick(&state, ms, &l, passed);
    summary = session.summary;
    rv_irq_restore(irq);
    act(actions, route);
    pump();
}

static const struct rv_accessory_callbacks callbacks = {on_event, on_received, on_sent, on_tick};

/* iPod identity and descriptors, which a computer syncs with; USB 2.10 with
 * BOS for the cars that ask for it; vendor request 0x53 answered with four
 * zero bytes, as UConnect head units expect. */
static const struct rv_accessory_config config = {
    .struct_size = sizeof config,
    .transport = RV_ACCESSORY_USB_HID,
    .identity = RV_ACCESSORY_IDENTITY_IPOD,
    .flags = RV_ACCESSORY_USB_210,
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

/* The connection's trace, in parts the log buffer holds. */
static void log_trace(void)
{
    struct trace_entry e;
    char line[LOG_LINE];
    for (uint32_t seq = trace_first(); trace_get(&seq, &e);) {
        trace_format(&e, line, sizeof line);
        if (rv_log_debug(self, "%s", line) >= LOG_FLUSH_BYTES)
            rv_log_flush(self);
    }
}

static void log_car(const struct iap2_session_summary *s)
{
    if (s->car_name[0] || s->car_model[0])
        rv_log_info(self, "Accessory: %s %s (%s)", s->car_manufacturer, s->car_model, s->car_name);
}

static void log_route(uint8_t route, uint8_t stall, uint8_t failure,
                      const struct iap2_session_summary *s)
{
    if (route == ROUTE_IAP2_UP) {
        rv_log_info(self, "iAP2");
        log_car(s);
    } else if (route == ROUTE_IAP1 && stall == WHY_NONE) {
        rv_log_info(self, "iAP1");
    } else if (route == ROUTE_IAP1) {
        rv_log_warn(self, "iAP1 after iAP2 stalled: %s", route_why_text(stall));
        log_car(s);
        log_trace();
    } else {
        rv_log_error(self, "The accessory stayed silent: %s", route_why_text(failure));
        if (stall != WHY_NONE)
            rv_log_error(self, "iAP2 stalled before: %s", route_why_text(stall));
        log_car(s);
        log_trace();
    }
    rv_log_flush(self);
}

static void follow_audio(void)
{
    struct rv_accessory_status status;
    rv_accessory_status(self, accessory, &status);
    uint32_t rate = 0;
    int on = status.active && media_audio_wanted(&rate);
    /* Apple's interface streams at the rate the car set. */
    if (status.host_rate == 44100 || status.host_rate == 48000)
        rate = status.host_rate;
    if (rate != 48000)
        rate = 44100;
    if (on == audio_on && (!on || rate == audio_rate))
        return;
    if (rv_accessory_audio(self, accessory, on, rate) == RV_OK || !on) {
        audio_on = (uint8_t)on;
        audio_rate = rate;
    }
}

static void poll(void *arg)
{
    (void)arg;
    static struct iap2_session_summary s;
    uint32_t irq = rv_irq_save();
    uint8_t route = state.route, stall = state.stall, failure = state.failure;
    /* The accessory may have disconnected or answered since the last tick. */
    uint8_t reconnect = reconnect_wanted && route == ROUTE_WAITING;
    uint8_t show = route == ROUTE_FAILED && !plug_reported;
    uint32_t c = connection;
    s = summary;
    reconnect_wanted = 0;
    if (show)
        plug_reported = 1;
    route_idle(&state, clock_us());
    rv_irq_restore(irq);

    if (reconnect) {
        int started = rv_accessory_reconnect(self, accessory) == RV_OK;
        irq = rv_irq_save();
        route_reconnecting(&state, clock_us(), started);
        rv_irq_restore(irq);
    }

    media_poll(route == ROUTE_IAP2_UP, c, &s);
    follow_audio();

    int settled = route == ROUTE_IAP2_UP || route == ROUTE_IAP1 || route == ROUTE_FAILED;
    if (settled && (route != logged_route || c != logged_connection)) {
        log_route(route, stall, failure, &s);
        logged_route = route;
        logged_connection = c;
    }
    if (show && !rv_setting_get_int(self, KEY_QUIET))
        rv_ui_push(self, "failed", NULL);
}

static const char *failed_detail(const struct rv_context *ctx)
{
    (void)ctx;
    return rv_setting_get_int(self, RV_SETTING_KEY_LOGGING) ? rv_text(self, RV_TEXT(failed, log))
                                                          : NULL;
}

static int failed_chosen(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index == 1)
        rv_setting_set_int(self, KEY_QUIET, 1);
    return 1;
}

static const rv_text_id failed_buttons[] = {RV_TEXT(failed, ok), RV_TEXT(failed, quiet)};

static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("failed", RV_TEXT(failed, title), RV_TEXT(failed, message), 0,
                     failed_buttons, failed_chosen, .dialog.detail_text = failed_detail),
};

static const struct rv_setting settings[] = {
    RV_SETTING_LOGGING(1),
    RV_SETTING_BOOL(KEY_QUIET, 0, 0),
};

static void unload(void)
{
    rv_timer_cancel(self, &poll_timer);
    if (accessory)
        rv_accessory_close(self, accessory);
    accessory = NULL;
    media_free();
}

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    media_init(self);
    route_init(&state);
    iap2_link_init(&link, RV_ACCESSORY_MESSAGE_BYTES);
    iap2_session_init(&session, &link, media_ops());
    if (rv_accessory_open(self, &config, &callbacks, NULL, &accessory) == RV_OK)
        poll_timer = rv_timer_start(self, POLL_MS, 1, poll, NULL);
    else
        accessory = NULL;
    return &descriptor;
}
