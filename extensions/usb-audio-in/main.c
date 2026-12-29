/* SPDX-License-Identifier: GPL-3.0-only */

/* USB Audio In: Settings > Computer picks Ask, Disk or USB Audio for a
 * computer. Ask shows a dialog when the computer asks for the disk. USB
 * Audio reconnects the iPod as a USB Audio 2.0 output with media keys:
 *
 * - Interfaces 0 and 1 are the audio function: the clock, mute and volume
 *   in interface 0, the stream of 16-bit stereo at 44.1 or 48 kHz on
 *   interface 1. The core's iso endpoint fills the ring, and the core's PCM
 *   output follows the host's clock from it.
 * - Interface 2 is a HID consumer control. Play/Pause, Next and Previous
 *   send their keys to the computer, and so do the clicks of a headphone
 *   remote's centre button. The wheel and remote try host volume keys once
 *   audio streams; an unpolled key falls back to local volume.
 * - The computer's volume control sets the iPod's volume, which keeps the
 *   stream at full scale.
 * - The status screen shows the stream and the volume, and keeps the
 *   display on, as the stock disk-mode screen does. */

#include "rv_api.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_menus.h"
#include "rv_pcm.h"
#include "rv_ui.h"
#include "rv_usb.h"
#include "service.h"
#include "uac.h"

static rv_extension_handle self;

enum { MODE = 1 };
enum { MODE_ASK, MODE_DISK, MODE_AUDIO };
enum { BAR_MS = 1500, KEY_WAIT_MS = 500, SCREEN_RETRY_MS = 1000 };
enum { REOPEN_IDLE_MS = 10000, REOPEN_WAKE_MS = 500 };
enum { RING_FRAMES = 4096, STREAM_INTERFACE = 1 };
enum { REMOTE_DB = 2 }; /* a remote's volume key on the iPod's volume */
enum { KEY_PLAY = 0xcd, KEY_NEXT = 0xb5, KEY_PREVIOUS = 0xb6, KEY_LOUDER = 0xe9, KEY_QUIETER = 0xea };

static const rv_text_id mode_labels[] = {RV_TEXT(ask), RV_TEXT(disk), RV_TEXT(audio)};
static const rv_text_id mode_captions[] = {RV_TEXT(ask_caption), RV_TEXT(disk_caption),
                                           RV_TEXT(audio_caption)};

static const struct rv_setting settings[] = {
    RV_SETTING_CHOICE(MODE, RV_TEXT(connection), MODE_ASK, mode_labels,
                      .captions = mode_captions),
};

/* A consumer control: one 16-bit usage per report, 0 for none. */
static const uint8_t hid_report[] = {
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00, 0x26, 0xff, 0x03, 0x19, 0x00,
    0x2a, 0xff, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xc0,
};

static const uint8_t descriptors[] = {
    /* The audio function: interfaces 0 and 1. */
    8, 11, 0, 2, 1, 0, 0x20, 0,
    9, 4, 0, 0, 0, 1, 1, 0x20, 0,
    /* AudioControl header (an I/O box), programmable clock, USB streaming
     * input, master mute and volume, headphone output. */
    9, 0x24, 1, 0, 2, 8, 64, 0, 0,
    8, 0x24, 10, UAC_CLOCK, 3, 7, 0, 0,
    17, 0x24, 2, UAC_INPUT, 1, 1, 0, UAC_CLOCK, 2, 3, 0, 0, 0, 0, 0, 0, 0,
    18, 0x24, 6, UAC_FEATURE, UAC_INPUT, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    12, 0x24, 3, UAC_HEADPHONES, 2, 3, 0, UAC_FEATURE, UAC_CLOCK, 0, 0, 0,
    /* Zero bandwidth until SET_INTERFACE selects alternate 1. */
    9, 4, STREAM_INTERFACE, 0, 0, 1, 2, 0x20, 0,
    9, 4, STREAM_INTERFACE, 1, 1, 1, 2, 0x20, 0,
    16, 0x24, 1, UAC_INPUT, 0, 1, 1, 0, 0, 0, 2, 3, 0, 0, 0, 0,
    6, 0x24, 2, 1, 2, 16,
    /* Adaptive: the iPod follows the host's clock. */
    RV_USB_ENDPOINT(RV_USB_ENDPOINT_02, 9, UAC_PACKET_BYTES, 4),
    8, 0x25, 1, 0, 0, 0, 0, 0,
    /* Media keys: interface 2. */
    9, 4, 2, 0, 1, 3, 0, 0, 0,
    9, 0x21, RV_USB_U16(0x111), 0, 1, 0x22, RV_USB_U16(sizeof hid_report),
    RV_USB_ENDPOINT(RV_USB_ENDPOINT_83, 3, 2, 4),
};

static struct uac_control uac = {.rate = 48000};
static struct rv_pcm_ring ring;
static struct rv_usb_transfer key;
static uint8_t report[4] __attribute__((aligned(4)));
static struct rv_timer *bar_timer;
static struct rv_timer *screen_timer; /* runs while the status screen may not open */
static struct rv_timer *key_timer; /* runs while the host may answer a volume key */
static struct rv_timer *reopen_timer;
static struct rv_timer *wake_timer;
static uint32_t connection; /* counts the questions */
static uint8_t chose, showing_bar, audio_open, output_open, shown_streaming, shown_muted;
static volatile uint8_t releasing; /* a key's release is queued or in flight */
static volatile uint8_t host_key_seen; /* the host polled a HID press */
static uint32_t shown_rate;
static int16_t shown_volume, key_volume;
static uint8_t volume_seen; /* the host's first volume, its restore, came */
static uint8_t keys_answered; /* the host answered a volume key: it takes them */

static void sync(void *arg);

/* Apple's USB device task. */
static int usb_control(void *arg, const struct rv_usb_setup *s, uint8_t *data)
{
    (void)arg;
    if (s->type == 0x81 && s->request == 6 && s->value == 0x2200 && s->index == 2) {
        memcpy(data, hid_report, sizeof hid_report);
        return sizeof hid_report;
    }
    if (s->type == 0x21 && s->request == 0x0a && s->index == 2)
        return 0; /* SET_IDLE */
    if (s->type == 0xa1) {
        unsigned n = uac_get(&uac, s->index, s->value, s->request, data);
        return n ? (int)n : -1;
    }
    if (s->type == 0x21 && s->request == UAC_CUR && data &&
        uac_set(&uac, s->index, s->value, data, s->length)) {
        rv_pcm_rate_set(self, uac.rate);
        rv_pcm_volume_set(self, uac_level(uac.volume), uac.muted);
        rv_ui_post(self, sync, NULL);
        return 0;
    }
    return -1;
}

static void usb_function_event(void *arg, enum rv_usb_function_event e, uint32_t value)
{
    (void)arg;
    if (e == RV_USB_FUNCTION_EVENT_ALTERNATE && (value & 0xff) == STREAM_INTERFACE)
        uac.streaming = (value >> 8) != 0;
    else if (e == RV_USB_FUNCTION_EVENT_INACTIVE)
        uac.streaming = 0;
    else
        return;
    rv_ui_post(self, sync, NULL);
}

static const struct rv_usb_function function = {
    .struct_size = sizeof function,
    .descriptors = descriptors,
    .descriptor_bytes = sizeof descriptors,
    .serial_suffix = 'A',
    .product = "iPod",
    .iso_ring = &ring,
    .event = usb_function_event,
    .control = usb_control,
};

static const struct rv_pcm_source source = {
    .struct_size = sizeof source,
    .flags = RV_PCM_FLAG_FOLLOW,
    .ring = &ring,
};

/* USB worker task: every press is followed by its release. */
static void key_done(struct rv_usb_transfer *t)
{
    if (t->result == RV_OK && (report[0] | report[1])) {
        if (t->actual == 2)
            host_key_seen = 1;
        report[0] = report[1] = 0;
        if (rv_usb_submit(self, t) == RV_OK)
            return;
    }
    releasing = 0;
}

static void press(uint16_t usage)
{
    if (key.busy || releasing)
        return;
    releasing = 1;
    report[0] = usage & 0xff;
    report[1] = usage >> 8;
    key = (struct rv_usb_transfer){.data = report, .bytes = 2, .endpoint = RV_USB_ENDPOINT_83,
                                   .done = key_done};
    if (rv_usb_submit(self, &key) != RV_OK)
        releasing = 0;
}

static void hide_bar(void *arg)
{
    (void)arg;
    bar_timer = NULL;
    showing_bar = 0;
    rv_ui_refresh(self, "audio");
}

/* The volume bar shows for BAR_MS after the last change. */
static void show_bar(void)
{
    shown_volume = uac.volume;
    showing_bar = 1;
    rv_timer_stop(self, &bar_timer);
    bar_timer = rv_timer_start(self, BAR_MS, hide_bar, NULL);
    rv_ui_refresh(self, "audio");
}

/* A host that does not poll the HID key leaves the wheel on the iPod's
 * volume. A polled key need not cause a USB Audio volume request. */
static void key_unanswered(void *arg)
{
    (void)arg;
    key_timer = NULL;
    if (uac.volume != key_volume)
        keys_answered = 1;
    else if (!keys_answered && !host_key_seen)
        uac.host_volume = 0;
}

/* Picks up what the computer changed: the stream, the rate, mute and the
 * volume. usb_control and usb_function_event post it to the UI task. */
static void sync(void *arg)
{
    (void)arg;
    if (!audio_open)
        return;
    if (key_timer && uac.volume != key_volume) {
        rv_timer_stop(self, &key_timer);
        keys_answered = 1;
    }
    int changed = shown_streaming != uac.streaming || shown_rate != uac.rate ||
                  shown_muted != uac.muted;
    shown_streaming = uac.streaming;
    shown_rate = uac.rate;
    shown_muted = uac.muted;
    if (shown_volume != uac.volume) {
        int bar = volume_seen && !uac.muted;
        shown_volume = uac.volume;
        volume_seen = 1;
        if (bar) {
            show_bar();
            return;
        }
    }
    if (changed)
        rv_ui_refresh(self, "audio");
}

/* A lock screen refuses the status screen. It opens after unlocking. */
static void show_audio(void *arg)
{
    (void)arg;
    screen_timer = NULL;
    /* A screen that waits to close stays for this connection. */
    if (audio_open && rv_ui_push(self, "audio", NULL) != RV_OK)
        screen_timer = rv_timer_start(self, SCREEN_RETRY_MS, show_audio, NULL);
}

/* The function stays open for one connection, so another extension may
 * open its own on the next. */
static void stop_audio(void)
{
    rv_timer_stop(self, &screen_timer);
    rv_timer_stop(self, &reopen_timer);
    rv_timer_stop(self, &wake_timer);
    rv_timer_stop(self, &key_timer);
    uac.streaming = uac.host_volume = 0;
    rv_pcm_close(self);
    output_open = 0;
    rv_usb_close(self);
    releasing = 0; /* close ends a queued key without key_done */
    rv_free(self, ring.frames);
    ring.frames = NULL;
    audio_open = 0;
}

/* The computer gets the audio function first; the output follows. A
 * refused connection leaves the iPod charging with its disk. */
static void start_audio(void)
{
    if (audio_open)
        return;
    ring = (struct rv_pcm_ring){.frames = rv_alloc(self, RING_FRAMES * 4), .size = RING_FRAMES};
    uac.streaming = uac.muted = 0;
    /* Try the host's volume keys once it streams. key_unanswered falls back
     * to the iPod's volume if the host never polls HID. */
    uac.host_volume = 1;
    volume_seen = keys_answered = 0;
    host_key_seen = 0;
    int result = !ring.frames ? RV_NO_MEMORY : rv_usb_open(self, &function, NULL);
    if (result == RV_OK && (result = rv_usb_select(self, RV_USB_MODE_FUNCTION)) != RV_OK)
        rv_usb_close(self);
    if (result != RV_OK) {
        rv_free(self, ring.frames);
        ring.frames = NULL;
        rv_usb_select(self, RV_USB_MODE_CHARGE);
        return;
    }
    audio_open = 1;
    output_open = rv_pcm_open(self, &source, NULL) == RV_OK;
    if (output_open) {
        rv_pcm_rate_set(self, uac.rate);
        struct rv_pcm_status s = {.struct_size = sizeof s};
        if (rv_pcm_status(self, &s) == RV_OK)
            uac.volume = uac_volume(s.volume);
    }
    show_audio(NULL);
}

/* A refused disk, as while USB Debug holds it, leaves the iPod charging. */
static void select_disk(void)
{
    if (rv_usb_select(self, RV_USB_MODE_DISK) != RV_OK)
        rv_usb_select(self, RV_USB_MODE_CHARGE);
}

static void usb_event(void *arg, enum rv_usb_event event)
{
    (void)arg;
    if (event == RV_USB_EVENT_COMPUTER) {
        int mode = rv_setting_int_get(self, MODE);
        if (mode == MODE_DISK) {
            select_disk();
        } else if (mode == MODE_AUDIO) {
            start_audio();
        } else {
            chose = 0;
            connection++;
            /* Without the dialog the computer gets the disk. */
            if (rv_ui_push(self, "ask", (void *)connection) != RV_OK)
                select_disk();
        }
        return;
    }
    /* The cable came out: close the dialog or the status screen. */
    if (audio_open)
        stop_audio();
    rv_ui_close(self, "ask");
    rv_ui_close(self, "audio");
}

/* Without the watch a waiting computer gets the disk. */
static void prefer_disk(int on)
{
    if (!on) {
        rv_usb_watch(self, usb_event, NULL);
        return;
    }
    rv_usb_watch(self, NULL, NULL);
    if (audio_open)
        stop_audio();
    rv_ui_close(self, "ask");
    rv_ui_close(self, "audio");
}

static const struct usb_audio_in_service service = {prefer_disk};

static void open_audio(void *arg)
{
    (void)arg;
    start_audio();
}

/* USB Audio opens its screen once the dialog has gone. */
static int ask_chosen(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    chose = 1;
    if (index == 0)
        select_disk();
    else if (!rv_timer_start(self, 1, open_audio, NULL))
        rv_usb_select(self, RV_USB_MODE_CHARGE);
    return 1;
}

/* Menu leaves the iPod charging, with the disk kept local. A question of an
 * earlier connection changes nothing: a new one took its place. */
static void ask_closed(const struct rv_context *ctx)
{
    if (!chose && (uint32_t)ctx->arg == connection)
        rv_usb_select(self, RV_USB_MODE_CHARGE);
}

static const char *audio_detail(const struct rv_context *ctx)
{
    (void)ctx;
    if (!output_open)
        return rv_text(self, RV_TEXT(output_busy));
    if (uac.muted)
        return rv_text(self, RV_TEXT(muted));
    if (!uac.streaming)
        return rv_text(self, RV_TEXT(choose_output));
    return rv_text(self, uac.rate == 44100 ? RV_TEXT(rate44) : RV_TEXT(rate48));
}

/* The bar squares the volume's place in its dB range, as a Mac's volume
 * slider draws it. */
static void audio_bar(const struct rv_context *ctx, uint32_t *value, uint32_t *maximum)
{
    (void)ctx;
    uint32_t place = (uint32_t)(uac.volume / UAC_STEP - UAC_MIN_DB);
    *value = place * place;
    *maximum = showing_bar && !uac.muted ? (uint32_t)(UAC_MIN_DB * UAC_MIN_DB) : 0;
}

/* The wheel and a remote's volume keys send the computer volume keys while it
 * streams and controls the volume (host_volume), and the computer then sets
 * the iPod's volume. At any other time they set the iPod's volume.
 * key_unanswered() clears host_volume for a computer that ignores the keys.
 * The buttons send media keys and stay here while the cable is in: the screen
 * leaves when it comes out. Menu closes a screen that was covered when the
 * cable came out. A remote's centre button sends Play/Pause for one click,
 * Next for two and Previous for three, as it does for the iPod's player. */
static int audio_input(const struct rv_context *ctx, const struct rv_input *in)
{
    (void)ctx;
    int remote = in->kind != RV_INPUT_KIND_WHEEL &&
                 (in->button == RV_BUTTON_REMOTE_CENTER || in->button == RV_BUTTON_VOLUME_UP ||
                  in->button == RV_BUTTON_VOLUME_DOWN);
    if (remote && !audio_open)
        return 0; /* the cable is out: the remote is the iPod's again */
    if (remote && in->button == RV_BUTTON_REMOTE_CENTER) {
        if (in->kind == RV_INPUT_KIND_RELEASE)
            press(KEY_PLAY);
        else if (in->kind == RV_INPUT_KIND_DOUBLE_CLICK)
            press(KEY_NEXT);
        else if (in->kind == RV_INPUT_KIND_TRIPLE_CLICK)
            press(KEY_PREVIOUS);
        return 1;
    }
    int delta = in->kind == RV_INPUT_KIND_WHEEL ? in->delta : 0;
    if (in->kind == RV_INPUT_KIND_PRESS) {
        if (in->button == RV_BUTTON_PLAY)
            press(KEY_PLAY);
        else if (in->button == RV_BUTTON_NEXT)
            press(KEY_NEXT);
        else if (in->button == RV_BUTTON_PREVIOUS)
            press(KEY_PREVIOUS);
        else if (in->button == RV_BUTTON_VOLUME_UP)
            delta = REMOTE_DB;
        else if (in->button == RV_BUTTON_VOLUME_DOWN)
            delta = -REMOTE_DB;
    }
    if (!delta)
        return in->kind == RV_INPUT_KIND_WHEEL || audio_open || in->button != RV_BUTTON_MENU;
    if (uac.host_volume && uac.streaming) {
        press(delta > 0 ? KEY_LOUDER : KEY_QUIETER);
        /* Even at a volume limit, or with an earlier key still queued,
         * a polling host will complete a press. Probe once per connection
         * unless a later USB volume request restores host control. */
        if (!key_timer && !host_key_seen && !keys_answered) {
            key_volume = uac.volume;
            key_timer = rv_timer_start(self, KEY_WAIT_MS, key_unanswered, NULL);
        }
        return 1;
    }
    int db = uac.volume / UAC_STEP + delta;
    db = db > 0 ? 0 : db < UAC_MIN_DB ? UAC_MIN_DB : db;
    uac.volume = db * UAC_STEP;
    rv_pcm_volume_set(self, uac_level(uac.volume), uac.muted);
    show_bar();
    return 1;
}

static void audio_opened(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_stop(self, &reopen_timer);
    rv_timer_stop(self, &wake_timer);
    shown_volume = uac.volume;
}

/* Backlight timeout may be queued at the same 10-second deadline as the
 * reopen. Wake after that event so the returned screen remains lit. */
static void wake_audio(void *arg)
{
    (void)arg;
    wake_timer = NULL;
    if (!audio_open)
        return;
    void *power = PowerController_Get();
    if (power) {
        PowerController_HandleBacklightOn(power);
        PowerController_ApplyBacklight(power, 0, PowerState_BacklightOn);
    }
}

/* The status screen returns after 10 seconds without button or wheel input. A game,
 * a video or a lock screen keeps it away. */
static void reopen_audio(void *arg)
{
    (void)arg;
    reopen_timer = NULL;
    if (!audio_open)
        return;
    uint32_t idle = rv_input_idle_ms();
    if (idle < REOPEN_IDLE_MS) {
        reopen_timer = rv_timer_start(self, REOPEN_IDLE_MS - idle, reopen_audio, NULL);
        return;
    }
    if (!rv_ui_popup_should_wait() && rv_ui_push(self, "audio", NULL) == RV_OK)
        wake_timer = rv_timer_start(self, REOPEN_WAKE_MS, wake_audio, NULL);
    else
        reopen_timer = rv_timer_start(self, REOPEN_IDLE_MS, reopen_audio, NULL);
}

static void audio_closed(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_stop(self, &bar_timer);
    rv_timer_stop(self, &wake_timer);
    showing_bar = 0;
    if (audio_open && !reopen_timer)
        reopen_timer = rv_timer_start(self, REOPEN_IDLE_MS, reopen_audio, NULL);
}

static const rv_text_id ask_buttons[] = {RV_TEXT(disk), RV_TEXT(audio)};

static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("ask", RV_TEXT(connection), RV_TEXT(computer_connected),
                     RV_TEXT(ask_detail), ask_buttons, ask_chosen,
                     .closed = ask_closed),
    RV_SCREEN_STATUS("audio", RV_TEXT(audio), RV_TEXT(computer_connected), 0,
                     .status.detail_text = audio_detail, .status.bar = audio_bar,
                     .status.input = audio_input,
                     .status.keep_awake = RV_KEEP_AWAKE_BACKLIGHT_ON,
                     .bitmap = RV_BITMAP("status-headphones"), .opened = audio_opened,
                     .closed = audio_closed),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LANGUAGE,
                  RV_ROW_SETTING(RV_TEXT(connection), MODE),
                  .pane = RV_PANE(.bitmap = RV_BITMAP("settings-computer"),
                                  .caption_setting = MODE)),
};

static void unload(void)
{
    rv_usb_watch(self, NULL, NULL);
    if (audio_open)
        stop_audio();
    key_timer = bar_timer = screen_timer = reopen_timer = wake_timer = NULL;
}

RV_DESCRIPTOR(descriptor, RV_SETTINGS(settings), RV_SCREENS(screens),
              RV_ENTRIES(entries), .service = &service, .unload = unload);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    rv_usb_watch(self, usb_event, NULL);
    return &descriptor;
}
