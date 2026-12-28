/* SPDX-License-Identifier: GPL-3.0-only */

/* What a turn of the wheel does. */

#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "../main.c"

enum { ROWS = 100, FAST = 1000, NORMAL = 18000, SLOW = 30000 };

static _Alignas(8) uint8_t view[0x400], wheel_state[0x40];
static uint32_t album_rows = ROWS, event_speed, given_speed;
static int touched, result_of_wheel, drawn;
static uint32_t box; /* the label in it, 0 while it is hidden */

static struct timer {
    void (*callback)(void *);
    int runs;
} timer;

uint32_t WheelEvent_GetSpeed(void *event)
{
    (void)event;
    return event_speed;
}

uint32_t WheelEvent_IsTouched(void *event)
{
    (void)event;
    return (uint32_t)touched;
}

int WheelAccumulator_IsFastTurn(void *state, uint32_t speed)
{
    return ((uint8_t *)state)[WheelAccumulator_accelerate] && speed && speed < 17000;
}

int WheelAccumulator_IsSlowTurn(void *state, uint32_t speed)
{
    return !((uint8_t *)state)[WheelAccumulator_accelerate] || !speed || speed >= 20000;
}

void box_show(uint32_t label)
{
    drawn++;
    box = label;
}

void box_hide(void)
{
    box = 0;
}

uint32_t labels_open(void *of)
{
    assert(of);
    return album_rows;
}

static uint32_t no_letters_from = ROWS;

static int long_gap; /* A to row 399, B from row 1600 */

uint32_t label_of(uint32_t row) /* ten rows for each letter */
{
    if (long_gap)
        return row < 400 ? 'A' : row < 1600 ? LABEL_NONE : 'B';
    assert(row < album_rows);
    return row / 10 == 7 || row >= no_letters_from ? LABEL_NONE : 'A' + row / 10;
}

uint32_t labels_step(uint32_t row, int direction)
{
    if (long_gap) { /* as in labels.c */
        uint32_t label = label_of(row);
        if (direction < 0 && row && label_of(row - 1) != label) {
            label = label_of(--row);
            if (label == LABEL_NONE)
                return row;
        }
        for (int i = 0; i < 500 && (row || direction > 0) && row < 1999; i++) {
            if (label_of(row + (uint32_t)direction) != label)
                return direction < 0 ? row : row + 1;
            row += (uint32_t)direction;
        }
        return row;
    }
    int to = ((int)row / 10 + direction) * 10;
    return to < 0 ? 0 : to >= ROWS ? ROWS - 1 : (uint32_t)to;
}

struct rv_timer *(rv_timer_start)(rv_extension_handle of, uint32_t ms,
                                  void (*callback)(void *), void *arg)
{
    (void)of, (void)arg;
    assert(ms == SHOWN_MS && !timer.runs);
    timer = (struct timer){callback, 1};
    return (struct rv_timer *)(void *)&timer;
}

void(rv_timer_stop)(rv_extension_handle of, struct rv_timer **t)
{
    (void)of;
    if (!*t)
        return;
    assert(timer.runs && *t == (struct rv_timer *)(void *)&timer);
    *t = NULL;
    timer.runs = 0;
}

/* WheelAccumulator_ConsumeMotion of the firmware, without its pause after 400 ms */
static uint32_t now;
static int counter_runs;

static int counter(int motion, uint32_t speed)
{
    int32_t *times = &RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t);
    int32_t *last = &RV_FIELD(wheel_state, WheelAccumulator_last_motion, int32_t);
    int32_t *rest = &RV_FIELD(wheel_state, WheelAccumulator_remainder, int32_t);
    uint32_t *due =
        &RV_FIELD(wheel_state, WheelAccumulator_acceleration_deadline, uint32_t);
    if (now > *due && *times < 16) {
        *times *= 2;
        *due = now + 350;
    }
    if (motion * *last < 0 || WheelAccumulator_IsSlowTurn(wheel_state, speed)) {
        *times = 1;
        *due = now + 350;
    }
    int sum = *rest + motion * *times;
    *last = motion;
    *rest = sum % 4;
    RV_FIELD(wheel_state, WheelAccumulator_last_event_time, uint32_t) = now;
    return sum / 4;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    (void)next, (void)a, (void)b, (void)d, (void)e, (void)f;
    given_speed = c;
    if (counter_runs)
        return (uint32_t)counter((int)b, c);
    return (uint32_t)result_of_wheel;
}

static uint32_t row(void)
{
    return RV_FIELD(list, CoverFlowList_selected_row, uint32_t);
}

static int album_steps; /* each step is an album at a normal speed */

/* The firmware's part: it keeps the row in the list. */
static int turn(int steps, uint32_t speed)
{
    static uint32_t next[2];
    result_of_wheel = steps;
    if (speed == FAST)
        RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t) = 16;
    else if (speed == NORMAL && album_steps)
        RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t) = 1;
    event_speed = speed;
    int moved = (int)count_steps(wheel_state, 1, 0, next), to = (int)row() + moved;
    RV_FIELD(list, CoverFlowList_selected_row, uint32_t) =
        (uint32_t)(to < 0       ? 0
                   : to >= ROWS ? ROWS - 1
                                : to);
    return moved;
}

/* An event 24 ms after the last one, counted as the firmware counts it. */
static int event(int motion, uint32_t speed)
{
    static uint32_t next[2];
    now += 24;
    event_speed = speed;
    return (int)count_steps(wheel_state, (uint32_t)motion, 0, next);
}

static void lift(void)
{
    touched = 0;
    assert(!turn(0, 0));
    touched = 1;
}

static void open_at(uint32_t at)
{
    build_albums(&album_rows, NULL);
    list = view + CoverFlowView_list;
    RV_FIELD(list, CoverFlowList_first, uint32_t) = 1;
    RV_FIELD(list, CoverFlowList_album_count, uint32_t) = ROWS;
    RV_FIELD(list, CoverFlowList_selected_row, uint32_t) = at;
    touched = 1;
    quick = QUICK_TIMES + 1;
}

int main(void)
{
    /* The counter doubles its steps. The albums follow later, up to four for a step. */
    open_at(50);
    int32_t *times = &RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t);
    static const int each[][2] = {{1, 1}, {2, 1}, {4, 2}, {8, 2}, {16, 4}};
    for (unsigned i = 0; i < sizeof each / sizeof *each; i++) {
        *times = each[i][0];
        assert(albums(wheel_state, *times) == each[i][1] && !left);
        assert(albums(wheel_state, -*times) == -each[i][1] && !left);
    }
    quick = 1; /* the counter ran before the turn was quick */
    *times = 16;
    assert(albums(wheel_state, 16) == 2 && !left);
    quick = 0; /* a turn that is not quick, however long */
    *times = 16;
    assert(albums(wheel_state, 16) == 1 && albums(wheel_state, -32) == -2);
    *times = 2; /* half an album is kept, but not for the other direction */
    assert(turn(1, NORMAL) == 0 && turn(1, NORMAL) == 1);
    assert(turn(1, NORMAL) == 0 && turn(-1, NORMAL) == 0 && turn(-1, NORMAL) == -1);
    turn(1, NORMAL);
    lift();
    assert(!left && !quick);

    /* The rate decides, not the length of the turn. 24 ms for each event. */
    uint32_t *time = &RV_FIELD(wheel_state, WheelAccumulator_last_event_time, uint32_t);
    *time = 1000;
    for (int i = 0; i < 100; i++, *time += 24) /* 125 a second */
        measure_rate(wheel_state, *time - 24, 3);
    assert(!quick);
    for (int i = 0; i < 20; i++, *time += 24) /* 167 a second */
        measure_rate(wheel_state, *time - 24, -4);
    assert(quick);
    for (int i = 0; i < 100; i++, *time += 24)
        measure_rate(wheel_state, *time - 24, 3);
    assert(quick);                            /* it may slow down a little */
    for (int i = 0; i < 20; i++, *time += 24) /* 42 a second */
        measure_rate(wheel_state, *time - 24, 1);
    assert(!quick);
    measure_rate(wheel_state, 0, 100); /* the first event has no time before it */
    assert(moved < 100);
    forget_rate();
    *time = 0;
    quick = QUICK_TIMES + 1;
    /* A long step does not bring the box before its time. */
    *times = 8;
    uint32_t *due =
        &RV_FIELD(wheel_state, WheelAccumulator_acceleration_deadline, uint32_t);
    *due = FAST_REST + 1;
    result_of_wheel = 24;
    event_speed = FAST;
    static uint32_t early[2];
    assert(count_steps(wheel_state, 1, 0, early) == 6 && !shown);
    *due = FAST_REST;
    result_of_wheel = 7;
    assert(count_steps(wheel_state, 1, 0, early) == 1 && !shown);
    result_of_wheel = 8;
    assert(count_steps(wheel_state, 1, 0, early) == 10 && shown == 'G');
    lift();
    *times = 1;
    album_steps = 1;

    /* The firmware counts with the speed. A slow turn moves one album for each event. */
    open_at(5);
    assert(turn(3, SLOW) == 1 && turn(-2, SLOW) == -1);
    assert(turn(1, SLOW) == 1 && given_speed == SLOW && turn(-1, SLOW) == -1);
    assert(turn(4, NORMAL) == 4 && given_speed == NORMAL);
    assert(turn(0, NORMAL) == 0 && turn(-6, NORMAL) == -6);
    assert(turn(20, NORMAL) == 20 && !shown); /* many steps, but not very fast */
    lift();

    /* A turn that stays fast goes from group to group. */
    open_at(0);
    assert(turn(8, NORMAL) == 8 && turn(16, NORMAL) == 16 && !shown && row() == 24);
    assert(turn(16, FAST) == 6 && row() == 30 && shown == 'D' && box == 'D' &&
           timer.runs);
    assert(turn(1, SLOW) == 10 && shown == 'E'); /* one group for each step */
    assert(!wheel_state[WheelAccumulator_accelerate] && given_speed == 0);
    assert(turn(-3, FAST) == -10 && shown == 'D');
    assert(turn(0, FAST) == 0 && shown == 'D');
    lift();
    assert(!shown && !timer.runs && !box);
    assert(turn(4, NORMAL) == 4 && wheel_state[WheelAccumulator_accelerate]);

    /* The box goes by itself too. */
    open_at(10);
    turn(16, FAST);
    turn(16, FAST);
    assert(shown && box == shown && timer.runs);
    timer.runs = 0;
    timer.callback(NULL);
    assert(!shown && !hide && !box);
    assert(turn(2, NORMAL) == 2);

    /* Another screen comes while the box shows. */
    for (int slides = 0; slides < 2; slides++) {
        open_at(10);
        turn(16, FAST);
        assert(box && timer.runs);
        result_of_wheel = 0;
        if (slides)
            slide_screen(NULL, NULL);
        else
            show_screen(NULL, NULL, NULL);
        assert(!shown && !box && !timer.runs);
    }

    /* The same label is written once. */
    open_at(85);
    turn(16, FAST);
    int before = drawn;
    turn(16, FAST);
    turn(16, FAST);
    assert(drawn == before && box == shown);
    lift();

    /* The ends. */
    open_at(85);
    turn(16, FAST);
    turn(16, FAST);
    assert(row() == 99 && box == shown);
    lift();

    /* Rows 70 to 79 have no letter. The groups go over them in both directions. */
    open_at(60);
    assert(turn(16, FAST) == 20 && row() == 80 && shown == 'I' && hide);
    assert(turn(-1, FAST) == -20 && row() == 60 && shown == 'G');
    lift();

    /* No letter follows: the box stays at the last one. */
    open_at(60);
    no_letters_from = 70;
    assert(turn(16, FAST) == 9 && row() == 69 && shown == 'G' && hide);
    assert(turn(1, FAST) == 0 && shown == 'G' && hide);
    no_letters_from = ROWS;
    lift();

    /* Rows that are not those on the screen: no groups. */
    open_at(0);
    album_rows = ROWS - 1;
    assert(turn(16, FAST) == 4 && turn(16, FAST) == 4 && !shown);
    album_rows = ROWS;
    lift();

    /* Before the first picture there is no list to read. */
    build_albums(&album_rows, NULL);
    quick = QUICK_TIMES + 1;
    result_of_wheel = 16;
    event_speed = FAST;
    static uint32_t next[2];
    assert(count_steps(wheel_state, 1, 0, next) == 4 && !shown);
    /* A turn that is not quick moves one album for each four positions, however long.
     * A finger that goes back or slows down for one event does not free the steps the
     * counter made before. */
    for (int slow = 0; slow < 2; slow++)
        for (int length = 80; length < 120; length++) {
            open_at(0);
            forget_rate();
            memset(wheel_state, 0, sizeof wheel_state);
            RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t) = 1;
            now = 1000;
            RV_FIELD(wheel_state, WheelAccumulator_last_event_time, uint32_t) = now;
            RV_FIELD(wheel_state, WheelAccumulator_acceleration_deadline, uint32_t) =
                now + 350;
            wheel_state[WheelAccumulator_accelerate] = 1;
            counter_runs = 1;
            int rows = 0;
            for (int i = 0; i < length; i++)
                rows += event(1, NORMAL);
            assert(rows >= length / 4 - 1 && rows <= length / 4 && !quick);
            assert(RV_FIELD(wheel_state, WheelAccumulator_multiplier, int32_t) == 16);
            assert(abs(event(slow ? 1 : -1, slow ? 20500 : NORMAL)) <= 1);
            for (int i = 0; i < 8; i++)
                assert(abs(event(1, NORMAL)) <= 1);
            counter_runs = 0;
        }

    /* 1200 rows without a letter: a step goes over them in both directions. */
    long_gap = 1;
    assert(step_group(399, 1) == 1201 && step_group(1600, -1) == -1600 + 0);
    long_gap = 0;
    leave_groups();
    unload();
    assert(!timer.runs && !box);
    return 0;
}
