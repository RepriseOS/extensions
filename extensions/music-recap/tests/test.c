/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <string.h>
#include "frames.h"
#include "wheel.h"

static uint16_t a[PIXELS], b[PIXELS], result[PIXELS];
static struct run first[PIXELS], second[PIXELS];

static unsigned channel(unsigned x, unsigned y, unsigned t)
{
    return (x * (32 - t) + y * t) / 32;
}

static void check_frames(void)
{
    assert(pack(a, first) == 2);
    static uint32_t bgra[PIXELS];
    for (unsigned theme = 0; theme < 4; ++theme) {
        paint_lights(a, theme);
        paint_lights(b, (theme + 1) % 4);
        for (unsigned i = 0; i < PIXELS; i += 17) {
            a[i] = i * 31;
            b[i] = i * 57;
        }
        assert(pack(a, first) == pack(a, NULL));
        assert(pack(b, second) == pack(b, NULL));
        for (unsigned t = 0; t <= 32; ++t) {
            render(result, first, second, t);
            render_canvas(bgra, first, second, t);
            for (unsigned i = 0; i < PIXELS; ++i) {
                unsigned red = channel(a[i] >> 11, b[i] >> 11, t);
                unsigned green = channel((a[i] >> 5) & 63, (b[i] >> 5) & 63, t);
                unsigned blue = channel(a[i] & 31, b[i] & 31, t);
                assert(bgra[i] == (0xff000000 | red << 19 | green << 10 | blue << 3));
                assert(result[i] == ((red << 11) | (green << 5) | blue));
            }
        }
        render(result, NULL, second, 32);
        assert(!memcmp(result, b, sizeof b));
    }
}

static void check_wheel(void)
{
    struct wheel_state w = {0};
    assert(!wheel_turn(&w, 6, 1, 1000, 0));
    assert(wheel_turn(&w, 12, 1, 51000, 0) == 1);
    assert(!wheel_turn(&w, 64, 1, 71000, 1));
    assert(!wheel_turn(&w, 70, 1, 300000, 0));
    assert(!wheel_turn(&w, 64, 1, 350000, 0));
    assert(wheel_turn(&w, 58, 1, 400000, 0) == -1);
    assert(!wheel_turn(&w, 52, 1, 450000, 0));
    assert(!wheel_turn(&w, 46, 2, 500000, 0));
    assert(!wheel_turn(&w, 40, 2, 1000000, 0));
    assert(wheel_turn(&w, 4, 2, 1050000, 0) == -1);
    assert(!wheel_turn(&w, -2, 2, 1100000, 0));
    assert(wheel_turn(&w, -8, 2, 1150000, 0) == -1);
}

int main(void)
{
    check_frames();
    check_wheel();
}
