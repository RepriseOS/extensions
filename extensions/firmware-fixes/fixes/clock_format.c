/* SPDX-License-Identifier: GPL-3.0-only */

/* Date & Time > 24 Hour Clock: PreferencesService_SyncFromFile gives the saved
 * choice to the clocks only when PreferencesService_time_format_24 differs from
 * it. Nothing sets that byte before the first sync, so it holds whatever was in
 * that memory. With On saved, a 1 left there keeps the clocks at 12 hours. The
 * byte is set here to a value that differs from both choices. */

#include "../fix.h"
#include "osos-2.0.5.h"

enum { NO_CHOICE = 2 };

static uint32_t sync_preferences(void *service, const void *next)
{
    RV_FIELD(service, PreferencesService_time_format_24, uint8_t) = NO_CHOICE;
    return rv_hook_next(next, (uint32_t)service, 0, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_PreferencesService_SyncFromFile_call, sync_preferences),
};

const struct fix clock_format = FIX(hooks);
