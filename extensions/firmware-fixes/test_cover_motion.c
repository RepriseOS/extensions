/* SPDX-License-Identifier: GPL-3.0-only */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "fixes/cover_motion.h"

enum { ONE = COVER_MOTION_ONE, ALBUM = 15 * ONE };

struct row {
    int32_t from, to, speed;
    uint32_t start_ms;
};

static struct cover_motion at(const struct row *row, uint32_t ms)
{
    return cover_motion_at(
        row->from, row->to, row->speed,
        cover_motion_phase(cover_motion_since(row->start_ms, ms), ONE));
}

/* A step changes neither the place nor the speed at that moment. */
static void step(struct row *row, uint32_t ms, int albums)
{
    struct cover_motion before = at(row, ms);
    *row = (struct row){before.value, row->to + albums * ALBUM, before.speed, ms};
    struct cover_motion after = at(row, ms);
    assert(abs(after.value - before.value) <= 1 &&
           abs(after.speed - before.speed) <= 1);
}

static void test_decay(void)
{
    for (uint32_t phase = 0; phase < 8 * ONE; phase++)
        assert(fabs(cover_motion_decay(phase) / 1073741824.0 -
                    exp(-(double)phase / ONE)) < 3e-5);
}

/* One step from rest: one way only, no overshoot, at rest in the end. */
static void test_single_step(int albums)
{
    struct row row = {0, 0, 0, 0};
    step(&row, 0, albums);
    int32_t last = 0;
    for (uint32_t ms = 0; ms <= 1100; ms++) {
        int32_t value = at(&row, ms).value;
        assert(abs(value) <= abs(row.to));
        assert(albums > 0 ? value >= last - 64 : value <= last + 64);
        last = value;
    }
    assert(last == row.to && at(&row, 1100).speed == 0);
}

/* A steady turn keeps a steady speed, and never runs past the target. */
static void test_steady_turn(uint32_t picture_ms, uint32_t step_ms, double most)
{
    struct row row = {0, 0, 0, 0};
    uint32_t begin = COVER_MOTION_CLOCK_END - 2000, stepped = 0;
    row.start_ms = begin;
    double sum = 0, change = 0, last = 0;
    int32_t value = 0;
    int pictures = 0;
    for (uint32_t ms = 0; ms < 4000; ms += picture_ms) {
        /* The clock returns to 0 in the middle of the turn. */
        uint32_t clock = (begin + ms) % (COVER_MOTION_CLOCK_END + 1);
        int32_t now = at(&row, clock).value;
        double speed = (double)(now - value) / picture_ms;
        value = now;
        assert(now <= row.to + 64);
        if (ms > 1500) {
            sum += speed;
            change += fabs(speed - last);
            pictures++;
        }
        last = speed;
        while (stepped < (ms + picture_ms) / step_ms) {
            step(&row, clock, 1);
            stepped++;
        }
    }
    printf("cover motion: picture %u ms, step %u ms: speed changes by %.0f%%\n",
           (unsigned)picture_ms, (unsigned)step_ms, 100 * change / sum);
    assert(pictures && change / sum < most);
}

static void test_turn_back(void)
{
    struct row row = {0, 0, 0, 0};
    for (uint32_t ms = 0; ms < 1000; ms += 50)
        step(&row, ms, 1);
    for (uint32_t ms = 1000; ms < 2000; ms += 50)
        step(&row, ms, -1);
    assert(at(&row, 3100).value == row.to && row.to == 0);
}

/* A cover that becomes the middle one goes on turning at the same pace. */
static void test_factor(void)
{
    enum { MIDDLE = ONE * 4 / 3 };

    int32_t speed = cover_motion_with_factor(-90 * ONE, ONE, MIDDLE);
    int64_t before = (int64_t)(-90 * ONE) * ONE, after = (int64_t)speed * MIDDLE;
    assert(llabs(before - after) <= MIDDLE);
    assert(cover_motion_with_factor(ONE, ONE, ONE) == ONE);
}

int main(void)
{
    test_factor();
    test_decay();
    test_single_step(1);
    test_single_step(-1);
    test_single_step(500);
    test_single_step(-500);
    test_steady_turn(33, 100, 0.15);
    test_steady_turn(33, 50, 0.15);
    test_steady_turn(48, 100, 0.15);
    test_steady_turn(16, 100, 0.15);
    test_steady_turn(33, 200, 0.3);
    test_turn_back();
    puts("cover motion: ok");
}
