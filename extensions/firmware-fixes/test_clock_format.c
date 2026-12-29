/* SPDX-License-Identifier: GPL-3.0-only */

/* The clocks get the saved 24-hour choice whatever the memory held before. */

#include <assert.h>
#include <stdio.h>

#include "fixes/clock_format.c"

static _Alignas(8) uint8_t service[0x100];
static uint8_t saved, clocks;
static int next_token;

/* Apple's sync: the clocks hear of the choice only when the byte differs. */
uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    assert(next == &next_token && a == (uint32_t)(uintptr_t)service);
    assert(!b && !c && !d && !e && !f);
    uint8_t *choice = &RV_FIELD(service, PreferencesService_time_format_24, uint8_t);
    if (*choice != saved)
        clocks = *choice = saved;
    return 7;
}

int main(void)
{
    for (int left = 0; left < 256; left++) {
        for (saved = 0; saved < 2; saved++) {
            RV_FIELD(service, PreferencesService_time_format_24, uint8_t) = (uint8_t)left;
            clocks = !saved;
            assert(sync_preferences(service, &next_token) == 7);
            assert(clocks == saved);
            assert(RV_FIELD(service, PreferencesService_time_format_24, uint8_t) == saved);
        }
    }
    puts("clock format: ok");
    return 0;
}
