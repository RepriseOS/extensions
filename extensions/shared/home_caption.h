/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include "rv_api.h"

/* For a filter of RV_SITE_MarqueeTextView_Draw_slot: draws the text, and one of these
 * captions beside a row of the home screen in a smaller font. The view measures the text
 * in there as well, and lets it scroll when it is too wide. */
uint32_t home_caption_draw(const rv_text_id *captions, uint32_t count, void *view,
                           const char *text, void *argument, const void *next);
