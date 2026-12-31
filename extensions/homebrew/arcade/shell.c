/* SPDX-License-Identifier: GPL-3.0-only */

/* Runs one PodBox Arcade cart, the package's cart.pbg, as an eApp.
 *
 * The engine (engine/) waits inside its calls: a dialog of ui.* asks the host
 * for frame after frame before it returns. An eApp shows a frame by returning
 * from its callback, so the cart runs on a stack of its own and wait_frame
 * switches back to the host's. */

#include "shell.h"

#include <string.h>

#include "eapp_draw.h"
#include "wheel.h"
#if __has_include("eapp_profile.h")
#include "eapp_profile.h"
#endif

/* What a cart gets on every player is 512 KB. The host gives out no larger
 * block, and the SDK's header takes 8 bytes of it. */
#define ARENA_BYTES (512 * 1024 - 8)
#define STACK_BYTES (64 * 1024)
#define CEILING 2000000 /* units after which the engine stops a call as hung */
#define PIECE_BYTES 4096
#define SOUND_RATE 22050
#define SOUND_RING 4096
/* Frames kept ahead of the voice, 139 ms: the host takes longer steps while
 * music plays. */
#define SOUND_QUEUED 3072
#define SOUND_BLOCK 256
#define MOST_REFUSED 32 /* dialogs of a cart that asks until it gets an answer */
#define MOST_TICKS 4 /* ticks a frame catches up before the time is given up */
#define MENU_HOLD_MS 1000
#define IDLE_MS (5 * 60 * 1000)
#define HOLD_CHECK_MS 300 /* reading the switch goes over a slow bus */
#define BANNER_MS 2500
#define EVENTS 16

/* switch.S */
void arcade_switch(void **save, void *const *resume);
/* present_arm.S */
void present_row_arm(const uint8_t *src, uint32_t *d0, uint32_t *d1, const uint32_t lut2[256],
                     int n);

struct vm *vm;
const struct eapp_frame *frame;

static uint8_t *stack;
static void *host_stack, *cart_stack;
static int finished;
static int can_end;       /* the cart waits where it can stop for good */
int leaving;
static int refused; /* dialogs asked for since then */

static struct eapp_file *cart;
static uint8_t *piece; /* PIECE_BYTES */
static struct eapp_sound_stream *stream;
static int32_t banner_until; /* when the banner goes; `banner` says if one is up */
static int banner = -1;

/* ---- input ---------------------------------------------------------------- */

static struct eapp_input_event events[EVENTS];
static unsigned first_event, last_event;
static int32_t turned;   /* the wheel since the last take_wheel, in clicks */
static int wheel_at = -1; /* the finger at the last frame */
static unsigned pressed; /* EAPP_HELD bits that went down since the last tick */
static unsigned ignored; /* and those still down from what came before */
static int menu_down, menu_tapped, menu_used;
static uint32_t menu_since, touched_ms;

/* The music's time as a button goes down, for a cart that judges by it. */
static void note_press(uint32_t button)
{
    static const uint8_t numbers[] = {
        [EAPP_BUTTON_PREVIOUS] = 1, [EAPP_BUTTON_NEXT] = 2,   [EAPP_BUTTON_MENU] = 3,
        [EAPP_BUTTON_PLAY] = 4,     [EAPP_BUTTON_CENTER] = 5,
    };
    if (vm && button < sizeof numbers && numbers[button] &&
        (button != EAPP_BUTTON_MENU || arcade_menu_is_game(vm)))
        beat_press(numbers[button] - 1);
}

static void on_input(const struct eapp_input_event *event)
{
    window_keep();
    touched_ms = eapp_ticks_ms();
    if (last_event - first_event < EVENTS)
        events[last_event++ % EVENTS] = *event;
    if (event->button == EAPP_BUTTON_MENU) {
        if (event->type == EAPP_INPUT_PRESS) {
            menu_down = 1;
            menu_used = 0;
            menu_since = touched_ms;
        } else if (event->type == EAPP_INPUT_RELEASE) {
            menu_tapped |= menu_down && !menu_used;
            menu_down = 0;
        }
    }
    if (event->type == EAPP_INPUT_RELEASE)
        ignored &= ~EAPP_HELD(event->button);
    if (event->type == EAPP_INPUT_PRESS && event->button != EAPP_BUTTON_WHEEL) {
        pressed |= EAPP_HELD(event->button);
        note_press(event->button);
    }
}

int next_event(struct eapp_input_event *event)
{
    if (first_event == last_event)
        return 0;
    *event = events[first_event++ % EVENTS];
    return 1;
}

/* The finger on the wheel as the engine counts it, -1 for none. */
static int wheel_position(void)
{
    return frame->wheel.touched ? wheel_engine_position(frame->wheel.position) : -1;
}

/* What is down now counts for nothing until it is let go. */
void forget_input(void)
{
    first_event = last_event;
    pressed = turned = menu_tapped = 0;
    ignored = frame->held;
    menu_used = 1;
    wheel_at = wheel_position();
    beat_forget_presses();
}

/* 1 once Menu has been down for a second; that press is no tap then. */
static int menu_held(void)
{
    if (!menu_down || menu_used || eapp_ticks_ms() - menu_since < MENU_HOLD_MS)
        return 0;
    menu_used = 1;
    return 1;
}

static unsigned engine_buttons(unsigned held)
{
    static const uint8_t bits[] = {
        [EAPP_BUTTON_MENU] = ARCADE_MENU,     [EAPP_BUTTON_CENTER] = ARCADE_SELECT,
        [EAPP_BUTTON_NEXT] = ARCADE_NEXT,     [EAPP_BUTTON_PREVIOUS] = ARCADE_PREV,
        [EAPP_BUTTON_PLAY] = ARCADE_PLAY,
    };
    unsigned out = 0;
    for (unsigned b = 0; b < sizeof bits; b++)
        if (bits[b] && held & EAPP_HELD(b))
            out |= bits[b];
    return out;
}

/* The buttons down now or since the last call. */
static unsigned take_buttons(void)
{
    unsigned held = engine_buttons((frame->held & ~ignored) | pressed);
    pressed = 0;
    return held;
}

int take_wheel(void)
{
    int clicks = turned;
    turned = 0;
    return clicks;
}

/* ---- frames --------------------------------------------------------------- */

void wait_frame(void)
{
    arcade_switch(&cart_stack, &host_stack);
    if (leaving)
        return;
    /* The motion of frame->wheel comes from a counter the UI task also takes
     * from. The position is always whole. */
    turned += wheel_moved(&wheel_at, wheel_position());
    if (frame->wheel.touched)
        touched_ms = eapp_ticks_ms();
}

static uint16_t pack(uint32_t rgb)
{
    return EAPP_RGB565(rgb >> 16 & 0xff, rgb >> 8 & 0xff, rgb & 0xff);
}

/* The cart's screen at twice its size, with the banner of an achievement over
 * it. The host shows its two buffers in turn, so every row is drawn. */
static void present(void)
{
    static uint32_t colours[256];
    const struct eapp_framebuffer *fb = &frame->framebuffer;
    uint32_t now = eapp_ticks_ms();
    int covered = 0;
    if (banner >= 0 && (int32_t)(now - banner_until) >= 0)
        banner = -1;
    if (banner < 0 && (banner = arcade_achieved(vm)) >= 0)
        banner_until = now + BANNER_MS;
    if (banner >= 0)
        covered =
            arcade_banner(vm, word(WORD_ACHIEVEMENT), arcade_scores(vm, NULL)->ach[banner].title);

    const struct arcade_screen *s = arcade_screen(vm);
    unsigned stride = fb->stride_pixels;
    arcade_present_lut(s, colours, pack);
    if (fb->pixels && s->width * 2 <= (int)fb->width && s->height * 2 <= (int)fb->height) {
        uint16_t *top = fb->pixels + (fb->height / 2 - s->height) * stride +
                        (fb->width / 2 - s->width);
        for (int y = 0; y < s->height; y++) {
            uint16_t *row = top + y * 2 * stride;
            present_row_arm(s->px + y * s->width, (uint32_t *)row, (uint32_t *)(row + stride),
                            colours, s->width / 8);
        }
    }
    if (covered)
        arcade_banner_undo(vm);
    arcade_presented(vm);
}

void show_text(const char *text)
{
    if (leaving)
        return;
    forget_input();
    while (!pressed) {
        eapp_fill_rect(&frame->framebuffer, 0, 0, EAPP_SCREEN_WIDTH, EAPP_SCREEN_HEIGHT, 0);
        letters_draw_wrapped(&frame->framebuffer, 12, 12, EAPP_SCREEN_WIDTH - 24, text, 0xffff, 2);
        wait_frame();
    }
    forget_input();
}

/* ---- sound ---------------------------------------------------------------- */

void fill_sound(void)
{
    static int16_t pcm[SOUND_BLOCK * 2];
    if (!stream)
        return;
    while (eapp_sound_stream_space(stream) >= SOUND_RING - SOUND_QUEUED + SOUND_BLOCK) {
        arcade_audio(vm, pcm, SOUND_BLOCK, SOUND_RATE);
        if (eapp_sound_stream_write(stream, pcm, SOUND_BLOCK) < SOUND_BLOCK)
            return;
    }
}

/* click(): a tick of 2 ms, or a beep of 60 ms with `beep`. */
static struct eapp_sound *clicks[2];
static int8_t click_pcm[2][1323];

static void make_clicks(void)
{
    static const uint16_t lengths[] = {44, sizeof click_pcm[0]};
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < lengths[i]; k++)
            click_pcm[i][k] = (int8_t)((k / 11 & 1 ? -40 : 40) * (lengths[i] - k) / lengths[i]);
        clicks[i] = eapp_sound_create(click_pcm[i], lengths[i], SOUND_RATE, 1, 8);
    }
}

static void on_click(void *ctx, int beep)
{
    (void)ctx;
    if (clicks[!!beep])
        eapp_sound_play(clicks[!!beep]);
}

/* ---- the engine's host ---------------------------------------------------- */

/* Through a block of the heap, as in store.c. */
static uint32_t cart_next(void *ctx, void *buffer, uint32_t bytes)
{
    (void)ctx;
    if (buffer) {
        uint32_t done = 0;
        while (done < bytes) {
            uint32_t most = bytes - done < PIECE_BYTES ? bytes - done : PIECE_BYTES;
            int got = eapp_file_read(cart, piece, most);
            if (got <= 0)
                break;
            memcpy((uint8_t *)buffer + done, piece, (size_t)got);
            done += (uint32_t)got;
        }
        return done;
    }
    uint32_t at = eapp_file_position(cart), left = eapp_file_size(cart) - at;
    if (bytes > left)
        bytes = left;
    return eapp_file_seek(cart, at + bytes) ? 0 : bytes;
}

static uint32_t on_cart_read(void *ctx, uint32_t at, void *buffer, uint32_t bytes)
{
    return eapp_file_seek(cart, at) ? 0 : cart_next(ctx, buffer, bytes);
}

static void on_print(void *ctx, const char *text, int length)
{
    (void)ctx;
    eapp_logf("%.*s", length, text);
}

static void on_yield(void *ctx)
{
    (void)ctx;
    fill_sound();
}

/* The weekday by Sakamoto's method, 0 for Sunday. */
static void on_date(void *ctx, int32_t out[7])
{
    static const uint8_t months[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    struct eapp_date_time now;
    (void)ctx;
    eapp_date_time(&now);
    int year = now.year - (now.month < 3);
    out[0] = now.year;
    out[1] = now.month;
    out[2] = now.day;
    out[3] = now.hour;
    out[4] = now.minute;
    out[5] = now.second;
    out[6] = (year + year / 4 - year / 100 + year / 400 + months[(now.month + 11) % 12] +
              now.day) % 7;
}

/* A frame of a dialog the engine drew: shown, then a tick's time waited. */
static int dialog_open, dialog_shown;

static int on_frame(void *ctx, unsigned *held, int *wheel)
{
    (void)ctx;
    if (leaving) {
        if (++refused == MOST_REFUSED)
            arcade_set_ceiling(vm, 1);
        return 0;
    }
    if (!held) {
        dialog_open = 0;
        store_running(1);
        forget_input();
        return 1;
    }
    if (!dialog_open) {
        dialog_open = dialog_shown = 1;
        store_running(0);
        forget_input();
    }
    uint32_t from = eapp_ticks_ms(), tick = 1000 / arcade_rate(vm);
    do {
        fill_sound();
        present();
        can_end = 1;
        wait_frame();
        can_end = 0;
        if (leaving)
            return 0;
    } while (eapp_ticks_ms() - from < tick);
    *held = take_buttons();
    *wheel = take_wheel();
    return 1;
}

#ifdef EAPP_PROFILE_H
static struct arcade_host host = {
#else
static const struct arcade_host host = {
#endif
    .print = on_print,
    .yield = on_yield,
    .date = on_date,
    .click = on_click,
    .translate = words_translate,
    .playing = music_playing,
    .control = music_control,
    .beat = &cart_beat,
    .tracks = &cart_tracks,
    .frame = on_frame,
    .store = &cart_store,
    .cart_read = on_cart_read,
};

/* ---- a cart from load to end ---------------------------------------------- */

static uint32_t tick_start; /* when tick 0 of the count was due */
static uint32_t ticks_run;

#ifdef EAPP_PROFILE_H
static char profile_section[24];
static uint32_t section_units, section_clock, section_tick;
static unsigned profile_yields;

static void on_profile_section(void *ctx, const char *name)
{
    (void)ctx;
    if (!vm || !eapp_profile_active()) {
        profile_section[0] = 0;
        return;
    }
    if (name) {
        eapp_format(profile_section, sizeof profile_section, "%s", name);
        section_units = arcade_units_now(vm);
        section_clock = tick_start;
        section_tick = ticks_run;
    } else {
        if (profile_section[0] && section_clock == tick_start &&
            section_tick == ticks_run) {
            uint32_t units = arcade_units_now(vm);
            if (units >= section_units)
                eapp_profile_section(profile_section, units - section_units);
        }
        profile_section[0] = 0;
    }
}

static void on_profile_yield(void *ctx)
{
    on_yield(ctx);
    /* The engine varies its yield positions between ticks. Space out reports
     * so profiling does not publish on every yield in a busy cart. */
    if (profile_yields++ % 8)
        return;
    if (!eapp_profile_active()) {
        host.yield = on_yield;
        host.prof = NULL;
        profile_section[0] = 0;
        return;
    }
    uint32_t function, offset;
    int32_t native;
    if (vm && arcade_where(vm, &function, 1, &offset, &native) > 0)
        eapp_profile_location(function, offset, native);
}
#endif

/* The count of due ticks starts over, so a pause is not caught up. */
static void restart_clock(void)
{
    tick_start = eapp_ticks_ms();
    ticks_run = 0;
}

static int tick(int draw, unsigned tapped_menu)
{
    unsigned held = (take_buttons() & ~ARCADE_MENU) | tapped_menu;
    arcade_input(vm, held, take_wheel(), wheel_position());
    music_tick();
    beat_tick();
    return arcade_tick(vm, draw);
}

/* Runs the ticks due by now, the last one drawn. */
static enum outcome run_ticks(void)
{
    int rate = arcade_rate(vm);
    uint32_t due = (eapp_ticks_ms() - tick_start) * rate / 1000 + 1;
    unsigned tapped_menu = 0;
    if (menu_tapped && arcade_menu_is_game(vm)) {
        menu_tapped = 0;
        tapped_menu = ARCADE_MENU;
    }
    if (due > ticks_run + MOST_TICKS) {
        arcade_skipped(vm, due - ticks_run - MOST_TICKS);
        restart_clock();
        due = 1;
    }
    while (ticks_run < due) {
        ticks_run++;
        if (!tick(ticks_run == due, tapped_menu))
            return FAILED;
        tapped_menu = 0;
        fill_sound();
        if (leaving || arcade_quit_asked(vm))
            return QUIT;
        if (dialog_shown || arcade_rate(vm) != rate) {
            dialog_shown = 0;
            restart_clock();
            ticks_run = 1;
            break;
        }
    }
    return PLAYING;
}

/* Around what stops the game: the cart is told, and what it changed is
 * written. */
static void pause(void)
{
    arcade_paused(vm);
    store_running(0);
    store_write(0);
    music_hold(1);
}

static void go_on(void)
{
    music_hold(0);
    beat_go_on();
    forget_input();
    store_running(1);
    restart_clock();
    touched_ms = eapp_ticks_ms();
}

static int hold_is_on(void)
{
    static uint32_t looked;
    static int on;
    uint32_t now = eapp_ticks_ms();
    if (now - looked >= HOLD_CHECK_MS) {
        looked = now;
        on = eapp_hold_locked();
    }
    return on;
}

/* Pauses for what asks for it; PLAYING when the game goes on. */
static enum outcome check_pauses(void)
{
    enum outcome next = PLAYING;
    int rank, board;
    if (menu_held() || eapp_ticks_ms() - touched_ms > IDLE_MS) {
        pause();
        next = pause_menu();
    } else if (menu_tapped && !arcade_menu_is_game(vm)) {
        pause();
        next = arcade_confirm(vm, word(WORD_QUIT_QUESTION), word(WORD_YES), word(WORD_NO), 1)
                   ? QUIT
                   : PLAYING;
        dialog_shown = 0;
    } else if (hold_is_on()) {
        pause();
        while (hold_is_on()) {
            present();
            wait_frame();
        }
    } else if ((board = arcade_score_shown(vm, &rank)) >= 0) {
        store_running(0);
        store_write(0);
        show_scores(board, rank);
    } else {
        return PLAYING;
    }
    if (leaving)
        return QUIT;
    if (next == PLAYING)
        go_on();
    return next;
}

static enum outcome play(void)
{
    enum outcome next;
    go_on();
    do {
        next = run_ticks();
        if (next != PLAYING)
            break;
        arcade_idle(vm);
        present();
        can_end = 1;
        wait_frame();
        can_end = 0;
        next = leaving ? QUIT : check_pauses();
    } while (next == PLAYING);
    return next;
}

static void show_error(void)
{
    static char text[256];
    const char *file = NULL;
    int line = 0;
    const char *message = arcade_error(vm, &file, &line, NULL);
    if (file)
        eapp_format(text, sizeof text, "%s:%d: %s", file, line, message);
    else
        eapp_format(text, sizeof text, "%s", message);
    show_text(text);
}

/* Asks over the kept game; Menu goes on with it. */
static int starts_over(void)
{
    int over = arcade_confirm(vm, word(WORD_CONTINUE_QUESTION), word(WORD_START_OVER),
                              word(WORD_CONTINUE), 1);
    dialog_shown = 0;
    return over;
}

static enum outcome run_cart(void *arena)
{
    enum outcome next = FAILED;
    if (eapp_file_seek(cart, 0) != 0)
        return QUIT;
    vm = arcade_load(arena, ARENA_BYTES, cart_next, NULL, &host,
                     (uint64_t)eapp_random() << 32 | eapp_random());
    if (!vm)
        return QUIT;
    if (arcade_error(vm, NULL, NULL, NULL)) {
        show_error();
        vm = NULL;
        return QUIT;
    }
    banner = -1;
    dialog_open = dialog_shown = 0;
    enum resumed resumed = resume_read(&host);
    if (resumed == RESUME_SPOILT) {
        vm = NULL;
        return leaving ? QUIT : RESTART;
    }
    arcade_set_ceiling(vm, CEILING);
    if (resumed == RESUME_READY) {
        int over = starts_over();
        if (leaving)
            resume_write();
        if (over || leaving) {
            vm = NULL;
            return leaving ? QUIT : RESTART;
        }
    }
    store_load();
    beat_start();
    forget_input();
    if (resumed == RESUME_READY) {
        cart_beat.listen(NULL, arcade_listening(vm));
        next = play();
    } else if (arcade_start(vm)) {
        next = play();
    }
    if (next != FAILED && !arcade_end(vm))
        next = FAILED;
    store_running(0);
    store_write(1);
    music_end();
    if (next == QUIT)
        resume_write();
    if (next == FAILED) {
        show_error();
        next = QUIT;
    }
    vm = NULL;
    return leaving ? QUIT : next;
}

static void cart_entry(void)
{
    /* The arena first: the host has two blocks of its size. */
    void *arena = window_open(eapp_alloc(ARENA_BYTES), ARENA_BYTES);
    piece = eapp_alloc(PIECE_BYTES);
    words_start();
    cart = eapp_file_open("cart.pbg");
    if (arena && piece && cart) {
        stream = eapp_sound_stream_create(SOUND_RATE, 2, 16, SOUND_RING);
        make_clicks();
        while (run_cart(arena) == RESTART)
            ;
    } else {
        show_text(word(cart ? WORD_NO_MEMORY : WORD_NO_FILE));
    }
    window_close();
    finished = 1;
    for (;;)
        arcade_switch(&cart_stack, &host_stack);
}

/* ---- the eApp ------------------------------------------------------------- */

static void start(void)
{
#ifdef EAPP_PROFILE_H
    /* Select the debug callbacks once. A normal cart keeps the same frame
     * handler and yield callback as the player without profiling support. */
    if (eapp_profile_active()) {
        host.yield = on_profile_yield;
        host.prof = on_profile_section;
        profile_yields = 0;
        profile_section[0] = 0;
    }
#endif
    stack = eapp_alloc(STACK_BYTES);
    if (!stack) {
        finished = 1;
        return;
    }
    /* What arcade_switch takes off a stack: r3 to r11, then the address to go
     * on at. */
    uint32_t *top = (uint32_t *)(((uintptr_t)stack + STACK_BYTES) & ~(uintptr_t)7) - 10;
    memset(top, 0, 9 * sizeof *top);
    top[9] = (uint32_t)(uintptr_t)cart_entry;
    cart_stack = top;
}

static void on_host_frame(const struct eapp_frame *drawn)
{
    window_keep();
    if (!finished) {
        frame = drawn;
        arcade_switch(&host_stack, &cart_stack);
    }
    if (finished)
        eapp_request_exit();
}

/* The host ends the app, as for a USB connection. A cart that waits for its
 * next tick or for a dialog's answer ends as after Quit. One under the pause
 * menu runs no further, and what it keeps is written for it. */
static void shutdown(void)
{
    window_keep();
    leaving = 1;
    if (can_end)
        arcade_switch(&host_stack, &cart_stack);
    if (vm && !finished && !arcade_error(vm, NULL, NULL, NULL)) {
        store_running(0);
        store_write(1);
        resume_write();
    }
    window_close();
}

const struct eapp eapp_application = {
    .start = start,
    .input = on_input,
    .frame = on_host_frame,
    .shutdown = shutdown,
    .handles_music_buttons = 1,
};
