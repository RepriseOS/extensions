/* SPDX-License-Identifier: GPL-3.0-only */

/* The blend against exact arithmetic, for each opacity, colour and shade behind it. */

#include "../blend.c"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 64, HEIGHT = 2 };

static uint16_t picture[HEIGHT * SCREEN_WIDTH], before[HEIGHT * SCREEN_WIDTH];
static uint32_t glass[HEIGHT * WIDTH], pixels[HEIGHT * WIDTH];

static void check(uint32_t opacity, uint32_t colour)
{
    for (int i = 0; i < HEIGHT * WIDTH; i++)
        glass[i] = opacity << 24 | colour * 0x10101;
    blend_in(pixels, glass, picture, WIDTH, HEIGHT);
    for (int i = 0; i < HEIGHT * WIDTH; i++) {
        int shade = i % WIDTH, five = shade >> 1;
        int behind[3] = {five << 3 | five >> 2, shade << 2 | shade >> 4,
                         five << 3 | five >> 2};
        assert(pixels[i] >> 24 == 255);
        for (int c = 0; c < 3; c++) {
            int exact = (int)colour + behind[c] * (255 - (int)opacity) / 255;
            assert(abs((int)(pixels[i] >> 8 * c & 255) - exact) <= 1);
        }
    }
}

int main(void)
{
    for (int i = 0; i < HEIGHT * SCREEN_WIDTH; i++) {
        unsigned shade = i % SCREEN_WIDTH % 64;
        picture[i] = (uint16_t)(shade >> 1 << 11 | shade << 5 | shade >> 1);
    }
    memcpy(before, picture, sizeof picture);
    for (uint32_t opacity = 0; opacity < 256; opacity++)
        for (uint32_t colour = 0; colour <= opacity; colour++)
            check(opacity, colour);
    /* Clear glass leaves the picture as it is, and nothing is written beside it. */
    check(0, 0);
    blend_out(picture, pixels, WIDTH, HEIGHT);
    assert(!memcmp(before, picture, sizeof picture));
    check(255, 0);
    blend_out(picture, pixels, WIDTH, HEIGHT);
    for (int i = 0; i < HEIGHT * SCREEN_WIDTH; i++)
        assert(picture[i] == (i % SCREEN_WIDTH < WIDTH ? 0 : before[i]));
    return 0;
}
