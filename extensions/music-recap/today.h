/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "osos-2.0.5.h"
#include "recap.h"

static inline struct recap_date recap_today(void)
{
    uint8_t date[DateTime_bytes] __attribute__((aligned(4))) = {0};
    RTC_ReadDateTime((struct DateTime *)date);
    return (struct recap_date){RV_FIELD(date, DateTime_year, uint16_t),
                               date[DateTime_month], date[DateTime_day]};
}
