/* SPDX-License-Identifier: GPL-3.0-only */

#include <assert.h>
#include <stdio.h>

#include "fixes/cover_arrival.h"

/* A cover starts and ends in the same places, goes one way only and has arrived once
 * 1/256 of its way is left in the firmware. */
int main(void)
{
    enum { WHOLE_WAY = 1 << 16 };

    int32_t last = cover_progress(0);
    assert(last == 0);
    for (int32_t gone = 1; gone <= WHOLE_WAY; gone++) {
        int32_t progress = cover_progress(gone);
        assert(progress >= last && progress - last <= 2 && progress >= gone);
        assert((progress == WHOLE_WAY) == (gone >= WHOLE_WAY - WHOLE_WAY / 256));
        last = progress;
    }
    puts("cover arrival: ok");
}
