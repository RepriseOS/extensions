/* SPDX-License-Identifier: GPL-3.0-only */

#include "marquee.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    struct saved_mask saved;
    const unsigned weights[] = {73, 110, 147, 184, 220};
    uint8_t image[32 * 12], original[sizeof image];
    for (unsigned i = 0; i < sizeof image; ++i)
        original[i] = (uint8_t)(255 - i);
    /* A wrapped copy can start or end inside the fade. Check the rest of
     * each row, including the sixth column and the stride padding. */
    for (int first = 0; first < 5; ++first) {
        for (int end = first + 1; end <= 5; ++end) {
            memcpy(image, original, sizeof image);
            fade_mask(&saved, image + first, 12, 32, first, end - first);
            for (int i = 0; i < 32 * 12; ++i) {
                unsigned value = original[i];
                int x = i % 12;
                if (x >= first && x < end)
                    value = value * weights[x] / 256;
                assert(image[i] == value);
            }
            restore_mask(&saved, image + first, 12, 32, end - first);
            assert(!memcmp(image, original, sizeof image));
        }
    }
    return 0;
}
