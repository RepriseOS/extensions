/* SPDX-License-Identifier: GPL-3.0-only */

/* Cover Flow Quick Scroll: the wheel moves Cover Flow as it moves Apple's lists. The
 * firmware has the same counter for Cover Flow. It gives the counter no speed there, and
 * each step is one album. With the speed the steps grow. A very fast turn goes from group
 * to group. A box shows the letter or the year. */

#include "box.h"
#include "ext.h"
#include "labels.h"
#include "osos-2.0.5.h"
#include "rv_ui.h"
#include "rv_sites.h"

rv_extension_handle self;

enum {
    FAST_STEPS = 8,      /* in one event */
    FAST_TIMES = 8,      /* the counter's factor after 1050 ms of a turn */
    FAST_REST = 210,     /* ms before the next factor: 1190 ms of a turn */
    MOST_SKIPPED = 1400, /* rows without a letter; a group of MOST_ROWS can follow */
    MORE_TIMES = 4,      /* the factor after 700 ms */
    QUICK_RATE = 144,    /* wheel positions a second: one and a half rounds */
    EASY_RATE = 120,     /* a quick turn ends below this */
    QUICK_TIMES = 4,     /* measurements of a quick turn before MOST_ALBUMS */
    RATE_MS = 200,       /* the rate is measured over this time */
    MOST_ALBUMS = 4,     /* for each step of the wheel */
    SHOWN_MS = 2000,     /* the box stays this long after the last step */
    OUTERMOST = -30,     /* after the filters of the other extensions */
};

static void *browser; /* of the albums in Cover Flow */
static uint8_t *list; /* its CoverFlowList, NULL before a picture */

static uint32_t shown;         /* the label in the box, 0 without a box */
static struct rv_timer *hide;  /* runs while groups are scrolled */
static int quick;              /* measurements since the wheel turns at QUICK_RATE */
static uint32_t moved, passed; /* positions and ms since the last measurement */
static int left;               /* steps that did not make an album yet */
static int left_of = 1;        /* the steps for an album then */

static uint32_t word(const void *pointer)
{
    return (uint32_t)(uintptr_t)pointer;
}

static void draw_again(void)
{
    if (list && RV_FIELD(list, CoverFlowList_first, uint32_t)) /* else it is closed */
        RV_FIELD(list - CoverFlowView_list, CoverFlowView_redraw, uint8_t) = 1;
}

static void leave_groups(void)
{
    rv_timer_cancel(self, &hide);
    box_free();
    if (shown)
        draw_again();
    shown = 0;
}

static void on_time(void *unused)
{
    (void)unused;
    hide = NULL;
    leave_groups();
}

/* The number of rows to the next or the last group. A step goes over rows without a
 * letter. It stays in the group when no other follows them. */
static int step_group(uint32_t row, int direction)
{
    uint32_t to = labels_step(row, direction), last = to;
    while (label_of(to) == LABEL_NONE) {
        uint32_t next = labels_step(to, direction);
        if (next == to || (label_of(next) == LABEL_NONE &&
                           ((int)next - (int)row) * direction > MOST_SKIPPED)) {
            to = last - (uint32_t)direction;
            break;
        }
        to = next;
    }
    uint32_t label = label_of(to);
    if (label == LABEL_NONE) {
        leave_groups();
    } else {
        rv_timer_cancel(self, &hide);
        hide = rv_timer_start(self, SHOWN_MS, 0, on_time, NULL);
        shown = hide ? label : 0;
        draw_again();
    }
    return (int)to - (int)row;
}

/* The row in front, or -1 while the albums are not known. */
static int front_row(void)
{
    if (!list || !browser)
        return -1;
    uint32_t row = RV_FIELD(list, CoverFlowList_selected_row, uint32_t);
    uint32_t count = labels_open(browser);
    return count == RV_FIELD(list, CoverFlowList_album_count, uint32_t) && row < count
               ? (int)row
               : -1;
}

/* The time before the counter doubles its steps again. */
static int rest_of(const void *wheel)
{
    return (
        int)(RV_FIELD(wheel, WheelAccumulator_acceleration_deadline, const uint32_t) -
             RV_FIELD(wheel, WheelAccumulator_last_event_time, const uint32_t));
}

static void forget_rate(void)
{
    moved = passed = 0;
    quick = left = 0;
}

/* `before` is the time of the last event. */
static void measure_rate(const void *wheel, uint32_t before, int motion)
{
    uint32_t now = RV_FIELD(wheel, WheelAccumulator_last_event_time, const uint32_t);
    if (!before) /* the counter starts */
        return;
    moved += (uint32_t)(motion < 0 ? -motion : motion);
    passed += now - before;
    if (passed < RATE_MS)
        return;
    int fast = moved * 1000 >= passed * (quick ? EASY_RATE : QUICK_RATE);
    quick = fast ? quick + 1 : 0;
    moved = passed = 0;
}

/* The albums for the steps of the firmware's counter. The counter doubles its steps every
 * 350 ms, in a turn of half a round a second too. Here only a quick turn moves more than
 * one album for each step: two at first, four when it stays quick. */
static int albums(const void *wheel, int steps)
{
    int times = RV_FIELD(wheel, WheelAccumulator_multiplier, const int32_t);
    int each = !quick || times < MORE_TIMES                  ? 1
               : times <= FAST_TIMES || quick <= QUICK_TIMES ? 2
                                                             : MOST_ALBUMS;
    int divisor = times > each ? times / each : 1;
    left = (steps < 0) != (left < 0) ? 0 : left * divisor / left_of;
    left_of = divisor;
    steps += left;
    left = steps % divisor;
    return steps / divisor;
}

/* The turn is long and fast enough for the groups. */
static int is_long_turn(void *wheel, int steps, uint32_t speed)
{
    int times = RV_FIELD(wheel, WheelAccumulator_multiplier, int32_t);
    return (steps >= FAST_STEPS || steps <= -FAST_STEPS) &&
           (times > FAST_TIMES ||
            (times == FAST_TIMES && rest_of(wheel) <= FAST_REST)) &&
           WheelAccumulator_IsFastTurn(wheel, speed);
}

static uint32_t count_steps(void *wheel, uint32_t motion, uint32_t no_speed,
                            const void *next)
{
    void *event = (void *)(uintptr_t)rv_hook_added(next);
    uint32_t speed = WheelEvent_GetSpeed(event);
    if (!WheelEvent_IsTouched(event)) {
        leave_groups();
        forget_rate();
        return rv_hook_next(next, word(wheel), motion, no_speed, 0, 0, 0);
    }
    RV_FIELD(wheel, WheelAccumulator_accelerate, uint8_t) = !hide;
    uint32_t before = RV_FIELD(wheel, WheelAccumulator_last_event_time, uint32_t);
    int steps = (int)rv_hook_next(next, word(wheel), motion, hide ? 0 : speed, 0, 0, 0);
    measure_rate(wheel, before, (int)motion);
    if (!steps)
        return 0;
    int direction = steps < 0 ? -1 : 1, row;
    if (hide) {
        row = front_row();
        if (row >= 0)
            return (uint32_t)step_group((uint32_t)row, direction);
        leave_groups();
        return (uint32_t)direction;
    }
    if (is_long_turn(wheel, steps, speed)) {
        row = front_row();
        if (row >= 0 && label_of((uint32_t)row) != LABEL_NONE)
            return (uint32_t)step_group((uint32_t)row, direction);
    }
    if (WheelAccumulator_IsSlowTurn(wheel, speed)) { /* one at most, as in the lists */
        left = 0;
        return (uint32_t)direction;
    }
    return (uint32_t)albums(wheel, steps);
}

static uint32_t draw_list(void *covers, const void *next)
{
    uint32_t result = rv_hook_next(next, word(covers), 0, 0, 0, 0, 0);
    list = covers;
    if (!shown)
        return result;
    const uint8_t *context = GLContext_GetCurrent();
    const uint8_t *tile =
        context ? RV_FIELD(context, GLContext_tile, const uint8_t *) : NULL;
    const uint8_t *surface =
        tile ? RV_FIELD(tile, GLTile_surface, const uint8_t *) : NULL;
    void *picture = NULL;
    GameGraphics_GetCurrentPixelBuffer(&picture);
    if (picture && surface &&
        RV_FIELD(surface, GameSurface_width, int32_t) == SCREEN_WIDTH &&
        RV_FIELD(surface, GameSurface_height, int32_t) == SCREEN_HEIGHT)
        box_draw(picture, shown);
    return result;
}

/* Cover Flow opens: the firmware makes its rows, then its first picture. */
static uint32_t build_albums(void *of, const void *next)
{
    leave_groups();
    forget_rate();
    list = NULL;
    browser = of;
    return rv_hook_next(next, word(of), 0, 0, 0, 0, 0);
}

static void unload(void)
{
    leave_groups();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_CoverFlowController_HandleWheel_ConsumeMotion_call,
                   count_steps),
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_DrawList_call, draw_list, OUTERMOST),
    RV_HOOK_FILTER(RV_SITE_CoverFlowModel_SelectAlbum_BuildMergedAlbums_call,
                   build_albums),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
