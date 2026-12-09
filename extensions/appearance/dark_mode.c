/* SPDX-License-Identifier: GPL-3.0-only */

#include "dark_mode.h"
#include "ext.h"
#include "look.h"
#include "schedule.h"
#include "style.h"

const rv_text_id dark_mode_labels[3] = {RV_TEXT_STOCK(auto), RV_TEXT_STOCK(on),
                                        RV_TEXT_STOCK(off)};
const rv_text_id dark_mode_captions[3] = {RV_TEXT(sunset_to_sunrise),
                                          RV_TEXT(dark_mode, always_dark),
                                          RV_TEXT(dark_mode, always_light)};
static int choice = DARK_OFF;

void dark_mode_set(int value)
{
    choice = value;
}

int dark_mode_auto(void)
{
    return choice == DARK_AUTO;
}

int dark_mode_wanted(void)
{
    struct schedule s;
    if (choice != DARK_AUTO)
        return choice == DARK_ON;
    schedule_read(&s);
    return schedule_night(&s);
}

const char *dark_mode_caption(void)
{
    const char *problem = look_problem(PANE_DARK), *note = look_appearance_note();
    if (problem)
        return problem;
    if (note)
        return note;
    if (choice == DARK_AUTO)
        return schedule_caption();
    return rv_text(self, dark_mode_captions[style_dark() ? DARK_ON : DARK_OFF]);
}
