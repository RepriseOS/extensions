/* SPDX-License-Identifier: GPL-3.0-only */

#include "style.h"

static struct style_state state;
struct style_state *style_state = &state;

const rv_text_id accent_labels[ACCENTS] = {
    RV_TEXT(theme),          RV_TEXT(accent, blue),
    RV_TEXT(accent, teal),   RV_TEXT(accent, green),
    RV_TEXT(accent, yellow), RV_TEXT(accent, orange),
    RV_TEXT(accent, red),    RV_TEXT(accent, pink),
    RV_TEXT(accent, purple), RV_TEXT(accent, graphite),
    RV_TEXT(accent, mono),
};
