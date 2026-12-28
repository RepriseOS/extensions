/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>

#include "wheel.h"

int main(void)
{
    for (int at = 0; at < WHEEL_CLICKS; at++)
        assert(wheel_engine_position((uint8_t)((119 - at) * 8 / 3)) == at);

    int last = -1;
    assert(wheel_moved(&last, 40) == 0); /* the first touch */
    assert(wheel_moved(&last, 43) == 3);
    assert(wheel_moved(&last, 41) == -2);
    assert(wheel_moved(&last, -1) == 0); /* a lift */
    assert(wheel_moved(&last, 90) == 0);
    assert(wheel_moved(&last, 2) == 8); /* over the top */
    assert(wheel_moved(&last, 94) == -4);

    int turned = 0;
    last = 0;
    for (int i = 1; i <= 3 * WHEEL_CLICKS; i++)
        turned += wheel_moved(&last, i % WHEEL_CLICKS);
    assert(turned == 3 * WHEEL_CLICKS);
    for (int i = 3 * WHEEL_CLICKS - 7; i >= 0; i -= 7)
        turned += wheel_moved(&last, i % WHEEL_CLICKS);
    assert(turned == last && last == 1);
    puts("arcade wheel passed");
}
