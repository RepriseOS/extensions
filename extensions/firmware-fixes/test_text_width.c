/* SPDX-License-Identifier: GPL-3.0-only */

/* The widths that text_width.c keeps against those of the fonts. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "fixes/text_width.c"

enum { FONT_SETS = 40, TASK = 7 };

static uint32_t asked, generation, task = TASK;

uint32_t(Kernel_GetCurrentTask_thunk)(void)
{
    return task;
}

static int width_of(uint32_t c, const uint32_t *font, uint32_t upper_case)
{
    uint32_t value = (c * 31 + font[0] * 7 + font[1] * 13 + generation) % 61;
    return (int)(c == 'W' ? value + 230 : value) + (upper_case ? 1 : 0);
}

int(Font_GetCharAdvance)(uint32_t c, const uint32_t *font, void *unused,
                         uint32_t upper_case)
{
    assert(!unused);
    asked++;
    return width_of(c, font, upper_case);
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    (void)next, (void)a, (void)b, (void)c, (void)d, (void)e, (void)f;
    generation++; /* a font was opened */
    return 0;
}

int(GraphicsContext_GetFontLineHeight)(void *context)
{
    (void)context;
    return 0;
}

int main(void)
{
    static const char text[] =
        "Wide words, W\xc3\xa4nde und \xe6\xbc\xa2\xe5\xad\x97 0123456789";

    enum { CHARACTERS = 35 };

    text_width_start();
    for (int round = 0; round < 20000; round++) {
        uint32_t set = (uint32_t)rand() % (round & 1 ? 3 : FONT_SETS);
        uint32_t font[2] = {0x1000 + set / 2 * 64 + (set & 1), set / 5};
        uint32_t flags = rand() % 8 ? 0 : FLAG_UPPER_CASE;
        int count = rand() % (CHARACTERS + 1), most = rand() % 2000, sum = 0, fit = 0;
        int all = 0, width = -1;
        const uint8_t *at = (const uint8_t *)text;
        task = rand() % 16 ? TASK : TASK + 1;
        if (!(rand() % 200))
            on_change1(0, NULL);
        for (int i = 0, open = 1; i < count; i++) {
            int one = width_of(decode(&at), font, flags);
            all += one;
            open &= sum + one <= most;
            if (open)
                sum += one, fit++;
        }
        assert(on_width(NULL, text, count, font, NULL, flags) == all);
        assert(on_fit(NULL, text, count, font, NULL, flags, most, &width) == fit);
        assert(width == sum);
    }
    uint32_t font[2] = {0x1000, 0};
    task = TASK;
    on_width(NULL, text, 5, font, NULL, 0);
    asked = 0;
    on_width(NULL, "ide", 3, font, NULL, 0);
    assert(!asked);
    font[0] = 0;
    assert(on_fit(NULL, text, 5, font, NULL, 0, 100, NULL) == 0);
    puts("text widths passed");
}
