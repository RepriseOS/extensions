/* SPDX-License-Identifier: GPL-3.0-only */

/* Which text the idle clock draws with each clock setting. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fixes/idle_clock_time.c"

static _Alignas(8) uint8_t strings[0x800], model[16];
static const char stock[] = "5:55";
static const char *out;
static int next_token, fits, nexts;

void *UI_GetResourceService(void)
{
    return strings;
}

void DateTime_GetCurrent(struct DateTime *out)
{
    memset(out, 0, DateTime_bytes);
    RV_FIELD(out, DateTime_hour, uint8_t) = 17;
    RV_FIELD(out, DateTime_minute, uint8_t) = 55;
}

/* Apple's short time with the 24-hour clock on. 0 when the text does not fit. */
int LanguageResourceService_FormatDate(void *service, char *out, uint32_t out_bytes,
                                       uint32_t kind, struct DateTime *date)
{
    assert(service == strings && kind == DateFormatKind_ShortTime);
    assert(RV_FIELD(strings, LanguageResourceService_time_format_24, uint8_t));
    if (!fits)
        return 0;
    return snprintf(out, out_bytes, "%02u:%02u", RV_FIELD(date, DateTime_hour, uint8_t),
                    RV_FIELD(date, DateTime_minute, uint8_t));
}

/* Apple's getter: the 12-hour time for the clock, nothing for the rest. */
uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    assert(next == &next_token && a == (uint32_t)(uintptr_t)model && !e && !f);
    nexts++;
    if (b != Property_String || c != Property_IdleClockTime)
        return 0;
    assert(d == (uint32_t)(uintptr_t)&out);
    out = stock;
    return 1;
}

static const char *get(uint32_t type, uint32_t property, int clock_24, int want_nexts)
{
    RV_FIELD(strings, LanguageResourceService_time_format_24, uint8_t) = (uint8_t)clock_24;
    out = NULL;
    nexts = 0;
    uint32_t answered = on_property(model, type, property, &out, &next_token);
    assert(nexts == want_nexts && answered == (out != NULL));
    return out;
}

int main(void)
{
    fits = 1;
    assert(!strcmp(get(Property_String, Property_IdleClockTime, 0, 1), "5:55"));
    assert(!strcmp(get(Property_String, Property_IdleClockTime, 1, 0), "17:55"));
    /* Another property, and the same id with another type, stay Apple's. */
    assert(!get(Property_String, Property_ShuffleImage, 1, 1));
    assert(!get(Resource_BMap, Property_IdleClockTime, 1, 1));
    fits = 0;
    assert(!strcmp(get(Property_String, Property_IdleClockTime, 1, 1), "5:55"));
    puts("idle clock time: ok");
    return 0;
}
