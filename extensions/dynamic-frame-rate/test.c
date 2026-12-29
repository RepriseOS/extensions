/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>

#include "main.c"

/* A model of the loop: `now` moves with the waits and the work of a pass. */
static uint32_t now, period, applied;
static int armed, expired, game, drawn_ticks;
static void *lists[12];

void *AnimationManager_Instance = lists;
uint8_t Backlight_state = Backlight_On;
uint32_t Lcd_powered_off;
uint32_t CpuSpeed_state[6] = {CpuSpeedRequest_Backlight};
uint32_t CpuSpeed_level = 3;
uint32_t CpuSpeed_dividers[4][4] = {
    {1, 2, 4, 2}, {2, 4, 8, 1}, {6, 12, 24, 1}, {12, 24, 24, 1}};
#define requests CpuSpeed_state[CpuSpeedState_requests / 4]
static uint8_t power[PowerController_game_running + 1];
static uint8_t showcase[BitmapShowcaseView_stopped + 1];
static char ui[ProcessRecord_queue + sizeof(void *)], queue, other, timer;

uint32_t Clock_GetMicroseconds(void)
{
    return now;
}

void *Process_GetCurrent(void)
{
    return ui;
}

static int smooth_motion;

int(rv_ui_smooth_motion_active)(void)
{
    return smooth_motion;
}

static uint32_t task = 7;

uint32_t Kernel_GetCurrentTask_thunk(void)
{
    return task;
}

uint32_t(rv_irq_save)(void)
{
    return 0;
}

void(rv_irq_restore)(uint32_t state)
{
}

void *PowerController_Instance = power;

void *PowerController_Get(void)
{
    return power;
}

static char strip;

void *GraniteLayerManager_Get(uint32_t output)
{
    return NULL;
}

void *GraniteLayerManager_GetLayer(void *manager, uint32_t index)
{
    return index == STRIP_LAYER ? &strip : NULL;
}

void *GamesService_Get(void)
{
    return NULL;
}

uint8_t GamesService_IsGameActive(void *service)
{
    return game;
}

uint32_t CpuSpeed_Apply_thunk(void)
{
    return ++applied;
}

void CpuSpeed_SetRequest_thunk(int set, uint32_t bits)
{
    requests = set ? requests | bits : requests & ~bits;
}

/* SetLevel needs the row of the level the clock runs at. */
static uint32_t row_in_use = 12;

void CpuSpeed_StepFaster(void)
{
    assert(CpuSpeed_dividers[CpuSpeed_level][0] == row_in_use);
    row_in_use = CpuSpeed_dividers[CpuSpeed_level - 1][0];
    CpuSpeed_level--;
}

void Timer_SetPeriod(void *t, uint32_t ms)
{
    period = ms;
    armed = 0;
}

void Timer_Start(void *t)
{
    armed = 1;
    expired = 0;
}

void Timer_Stop(void *t)
{
    armed = expired = 0;
}

void Timer_PostExpiry(void *t)
{
    expired = 1;
}

/* What happens during the next wait: a message `message_ms` into it. */
static uint32_t message_ms, message_kind;
static int wait_site, message_site, showcase_site, power_site;

static void send(uint32_t kind, void *to)
{
    on_message(&other, to, &kind, 0, &message_site, 0);
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    if (next == &showcase_site)
        drawn_ticks++;
    if (next != &wait_site)
        return 1;
    assert(armed || expired); /* the wait ends */
    if (expired)
        return 1;
    if (message_kind && message_ms <= period) {
        uint32_t kind = message_kind;
        now += message_ms * 1000;
        message_kind = 0;
        send(kind, &queue);
        if (expired)
            return 1;
        now += (period - message_ms) * 1000;
    } else {
        now += period * 1000;
    }
    armed = 0;
    return 1;
}

/* One wait and the pass behind it. Returns the time from pass to pass in ms. */
static uint32_t pass(int picture, uint32_t cost_us)
{
    uint32_t from = pass_at;
    on_wait(NULL, NULL, NULL, &wait_site);
    on_start_timer(&timer, NULL);
    if (picture)
        on_commit(&other, NULL);
    now += cost_us;
    return (pass_at - from) / 1000;
}

static void rest(void)
{
    for (int i = 0; i < 200; i++)
        pass(0, 100);
}

/* A canvas for `seconds`: its timer sends a message, the pass that handles it
 * starts the timer again, and the next pass draws. Returns the passes, and counts
 * the messages handled and the pictures. */
static uint32_t handled, made;

static uint32_t canvas(uint32_t tick_ms, int draws, uint32_t seconds)
{
    uint32_t passes = 0, due = now, end = now + seconds * 1000000;
    int dirty = 0;
    handled = made = 0;
    for (; (int32_t)(end - now) > 0; passes++) {
        message_ms = (int32_t)(due - now) > 0 ? (due - now + 999) / 1000 : 0;
        message_kind = EventMessage_Timer;
        pass(dirty, dirty ? 5000 : 100);
        assert(passes < 2 || (requests & CpuSpeedRequest_Backlight));
        made += (uint32_t)dirty;
        dirty = 0;
        if (!message_kind) {
            handled++;
            dirty = draws;
            due = now + tick_ms * 1000;
        }
    }
    message_kind = 0;
    return passes;
}

int main(void)
{
    RV_FIELD(ui, ProcessRecord_queue, void *) = &queue;
    now = 5000000;
    on_start_timer(&timer, NULL);

    /* At rest the loop runs once a second and the CPU request is gone. */
    rest();
    assert(pass(0, 100) == IDLE_MS);
    assert(!(requests & CpuSpeedRequest_Backlight));

    /* A message to another queue changes nothing. */
    send(EventMessage_Wheel, &other);
    assert(pass(0, 100) == IDLE_MS);

    /* Waiting power events get passes at Apple's pace. */
    RV_FIELD(power, PowerController_event_count, uint32_t) = 1;
    assert(pass(0, 100) == STEADY_MS && pass(0, 100) == STEADY_MS);
    RV_FIELD(power, PowerController_event_count, uint32_t) = 0;
    assert(pass(0, 100) == IDLE_MS);
    /* One from another task ends a wait. */
    task = 8;
    waiting = ANY_MESSAGE;
    on_power_event(power, 0, &power_site);
    assert(expired && waiting == NOTHING);
    task = 7;
    rest();

    /* A sender that blocks never waits longer than Apple's pass, even when the
     * pass it causes comes before its message. */
    blocked_senders = unseen = 1;
    assert(pass(0, 100) <= STEADY_MS && pass(0, 100) <= STEADY_MS &&
           pass(0, 100) <= STEADY_MS);
    blocked_senders = 0;
    rest();

    /* The same holds for a second sender while the first one is handled. */
    count_blocked(1);
    count_blocked(1);
    count_blocked(-1);
    assert(pass(0, 100) <= STEADY_MS && pass(0, 100) <= STEADY_MS);
    count_blocked(-1);
    rest();
    assert(pass(0, 100) == IDLE_MS);

    /* A screen that moves by itself draws on timer messages. The CPU speed is up
     * from its second picture on, and goes down after the last one. */
    assert(!(requests & CpuSpeedRequest_Backlight));
    for (int i = 0; i < 100; i++) {
        message_ms = 16;
        message_kind = EventMessage_Timer;
        pass(1, 5000);
        assert(i < 2 || (requests & CpuSpeedRequest_Backlight));
    }
    message_kind = 0;
    rest();
    assert(!(requests & CpuSpeedRequest_Backlight));
    /* A single picture leaves it down. */
    pass(1, 5000);
    for (int i = 0; i < 20; i++) {
        pass(0, 100);
        assert(!(requests & CpuSpeedRequest_Backlight));
    }

    /* A strip that updates by itself leaves the loop at rest. */
    rest();
    for (int i = 0; i < 20; i++) {
        on_commit(&strip, NULL);
        assert(pass(0, 100) == IDLE_MS);
        assert(!(requests & CpuSpeedRequest_Backlight));
    }
    task = 8;
    on_commit(&strip, NULL);
    assert(!foreign);
    task = 7;

    /* A picture of another task ends the wait and raises the CPU speed. */
    assert(!(requests & CpuSpeedRequest_Backlight));
    task = 8;
    waiting = ANY_MESSAGE;
    expired = 0;
    on_commit(&other, NULL);
    assert(expired && waiting == NOTHING);
    task = 7;
    pass(0, 100);
    assert(requests & CpuSpeedRequest_Backlight);
    /* One drawn just before a sleep of 40 minutes is old after it. */
    now += 40u * 60 * 1000000;
    pass(0, 100);
    pass(0, 100);
    assert(!foreign && !(requests & CpuSpeedRequest_Backlight));
    rest();

    /* The backlight went off and on: Apple has set the request again. */
    Backlight_state = 0;
    pass(0, 100);
    Backlight_state = Backlight_On;
    requests |= CpuSpeedRequest_Backlight;
    pass(0, 100);
    assert(!(requests & CpuSpeedRequest_Backlight));

    /* Input ends the wait when it comes, and raises the CPU speed before the
     * pass. The next pass draws at once. */
    message_ms = 300;
    message_kind = EventMessage_Wheel;
    assert(pass(0, 100) == 300);
    assert(requests & CpuSpeedRequest_Backlight);
    assert(pass(1, 5000) <= 1);

    /* In a game the wheel leaves the wait alone and a key ends it. */
    rest();
    power[PowerController_game_running] = 1;
    message_ms = 300;
    message_kind = EventMessage_Wheel;
    assert(pass(0, 100) == IDLE_MS);
    assert(!recent_input);
    message_kind = EventMessage_KeyDown;
    assert(pass(0, 100) == 300);
    assert(recent_input);
    power[PowerController_game_running] = 0;
    pass(1, 5000);

    /* Pictures are FAST_MS apart while input is recent. */
    for (int i = 0; i < 10; i++)
        assert(pass(1, 5000) == FAST_MS);
    /* An expensive picture is followed by the next one after the shortest wait.
     * The timer ends it, so the UI blocks and the tasks that send input run. */
    pass(1, 40000);
    for (int i = 0; i < 5; i++) {
        expired = 0;
        assert(pass(1, 40000) == 40 + YIELD_MS);
        assert(!expired);
    }
    /* A message during a short wait does not shorten it. */
    pass(1, 5000);
    message_ms = 3;
    message_kind = EventMessage_Wheel;
    assert(pass(1, 5000) == FAST_MS);

    uint32_t end;
    /* Covers that follow the wheel are drawn at even times, though their cost varies.
     * The rate rises once they stay cheap. */
    rest();
    lists[0] = &other;
    message_ms = 1;
    message_kind = EventMessage_Wheel;
    pass(1, 27000);
    pass(1, 27000);
    for (int i = 0; i < 25; i++) {
        message_kind = EventMessage_Wheel;
        assert(pass(1, i % 5 ? 21000 : 27000) == 31);
    }
    for (end = now + EVEN_US; (int32_t)(end - now) > 0;) {
        message_kind = EventMessage_Wheel;
        pass(1, 10000);
    }
    pass(1, 10000);
    assert(pass(1, 10000) == FAST_MS);
    /* A slow picture from before the turn does not hold the rate down. */
    message_kind = EventMessage_KeyDown;
    pass(1, 10000);
    pass(1, 29000);
    message_kind = EventMessage_Wheel;
    pass(1, 10000);
    message_kind = 0;
    pass(1, 10000);
    assert(pass(1, 10000) == FAST_MS);
    /* A slide after a key follows the cost of each picture. */
    message_kind = EventMessage_KeyDown;
    pass(1, 27000);
    pass(1, 27000);
    pass(1, 15000);
    assert(pass(1, 15000) == 19);
    message_kind = 0;
    lists[0] = NULL;

    /* A running animation without input. */
    rest();
    lists[0] = &other;
    pass(1, 1000);
    pass(1, 1000);
    assert(pass(1, 1000) == DRIFT_MS);
    assert(requests & CpuSpeedRequest_Backlight);
    /* It stands still while the panel is off. */
    Lcd_powered_off = 1;
    rest();
    assert(pass(0, 100) == IDLE_MS);
    Lcd_powered_off = 0;
    lists[0] = NULL;
    /* Values that follow a timer stay linked and count as rest. */
    lists[1] = &other;
    rest();
    assert(pass(0, 100) == IDLE_MS);

    /* A crowd of timer messages gets Apple's rhythm. */
    uint32_t passes = 0;
    end = now + 5000000;
    for (; (int32_t)(end - now) > 0; passes++) {
        message_ms = 20;
        message_kind = EventMessage_Timer;
        pass(0, 100);
    }
    message_kind = 0;
    /* The first second still answers each of its 50 messages with two passes. */
    assert(passes <= 100 + 4 * 1000 / STEADY_MS + 5);
    rest();

    /* A canvas with Smooth Motion moves without input. The CPU speed stays up. */
    smooth_motion = 1;
    canvas(16, 1, 2);
    canvas(16, 1, 4);
    assert(made >= 4 * 55 && made <= 4 * 63);
    canvas(1, 1, 4);
    assert(made >= 4 * 55 && made <= 4 * 63);
    /* Ticks that draw nothing cost at most two passes each FAST_MS. */
    canvas(16, 0, 2);
    assert(canvas(16, 0, 4) <= 4 * 130 && handled >= 4 * 50);
    canvas(1, 0, 2);
    assert(canvas(1, 0, 4) <= 4 * 130);
    /* Afterwards the loop rests. */
    smooth_motion = 0;
    rest();
    assert(pass(0, 100) == IDLE_MS && !(requests & CpuSpeedRequest_Backlight));

    /* The drifting cover gets its ticks at Apple's pace. A slow pass adds none. */
    RV_FIELD(power, PowerController_showcase_enabled, uint8_t) = 1;
    RV_FIELD(showcase, BitmapShowcaseView_windows, void *) = &other;
    void *client = showcase + BitmapShowcaseView_frame_client;
    on_showcase(client, &showcase_site);
    pass(1, 1000);
    on_showcase(client, &showcase_site);
    drawn_ticks = 0;
    end = now + 3300000;
    while ((int32_t)(end - now) > 0) {
        pass(1, 1000);
        on_showcase(client, &showcase_site);
    }
    assert(drawn_ticks >= 90 && drawn_ticks <= 104);
    assert(pass(1, 1000) == SHOWCASE_MS);
    on_showcase(client, &showcase_site);
    /* Meanwhile the slower levels run at half the full speed. The change is made at a
     * faster level. It ends with the backlight. */
    assert(clock_floor == 1 && CpuSpeed_dividers[3][0] == 2 &&
           CpuSpeed_dividers[2][0] == 2 && CpuSpeed_level == 1);
    CpuSpeed_level = 3;
    row_in_use = CpuSpeed_dividers[3][0];
    Backlight_state = 0;
    pass(1, 1000);
    on_showcase(client, &showcase_site);
    assert(clock_floor == 3 && CpuSpeed_dividers[3][0] == 12 && CpuSpeed_level == 1);
    Backlight_state = Backlight_On;
    pass(1, 1000);
    on_showcase(client, &showcase_site);
    assert(clock_floor == 1);
    /* The loading picture turns at Apple's pace next to it. */
    on_daisy(&other, &showcase_site);
    on_showcase(client, &showcase_site);
    assert(pass(1, 1000) == STEADY_MS);
    pass(1, 150000);
    on_showcase(client, &showcase_site);
    drawn_ticks = 0;
    pass(1, 1000);
    on_showcase(client, &showcase_site);
    assert(drawn_ticks <= 2);

    raise_cpu();
    assert(clock_floor == 3 && CpuSpeed_dividers[2][0] == 6 &&
           CpuSpeed_dividers[3][0] == 12 && CpuSpeed_dividers[3][1] == 24);

    /* A game keeps the full speed. */
    message_kind = EventMessage_KeyDown;
    message_ms = 5;
    pass(0, 100);
    pass(0, 100);
    game = 1;
    rest();
    assert(requests & CpuSpeedRequest_Backlight);
    puts("frame rate: ok");
}
