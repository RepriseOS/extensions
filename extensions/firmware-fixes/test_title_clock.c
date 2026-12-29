/* SPDX-License-Identifier: GPL-3.0-only */

/* Which text a scrolling title draws. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fixes/title_clock.c"

void *const TitleClock_vtable[1] = {0};
static void *const other_vtable[1] = {0};
static _Alignas(8) uint8_t view[0x200], model[16];
static const char title[] = "Cover Grid", now[] = "6:33 PM";
static const char *drawn;
static int loads, next_token;

/* The view reads its model's text again only without a valid copy. */
void TextView_LoadText(void *v)
{
    assert(v == view);
    loads++;
    if (!RV_FIELD(view, TextView_cached_text_valid, uint8_t))
        RV_FIELD(view, TextView_text, const char *) = now;
    RV_FIELD(view, TextView_cached_text_valid, uint8_t) = 1;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    assert(next == &next_token && a == (uint32_t)(uintptr_t)view && c == 5);
    assert(!d && !e && !f);
    drawn = b == (uint32_t)(uintptr_t)now ? now : title;
    assert(b == (uint32_t)(uintptr_t)drawn);
    return 7;
}

static void draw(const void *source, const void *vtable, const char *want,
                 int want_loads)
{
    RV_FIELD(view, View_model, const void *) = source;
    RV_FIELD(model, 0, const void *) = vtable;
    RV_FIELD(view, TextView_text, const char *) = title;
    RV_FIELD(view, TextView_cached_text_valid, uint8_t) = 1;
    loads = 0;
    assert(draw_title(view, title, (void *)5, &next_token) == 7);
    assert(drawn == want && loads == want_loads);
}

int main(void)
{
    draw(model, TitleClock_vtable, now, 1);
    draw(model, other_vtable, title, 0); /* a list row or a song title */
    draw(NULL, NULL, title, 0);
    puts("title clock: ok");
    return 0;
}
