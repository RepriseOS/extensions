/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once
#include <stdint.h>

enum {
    RTL_METADATA_ENABLED = 1,
    RTL_METADATA_LEFT_ELLIPSIS = 2,
    RTL_METADATA_SCROLL_FROM_RIGHT = 4,
};

/* RightFlow sets this before the first screen glyph preload. */
void (rtl_set_metadata_policy)(uint32_t policy);

/* Languages calls this at startup if the locale list contains Hebrew. */
void (rtl_prepare_hebrew_ui)(void);
