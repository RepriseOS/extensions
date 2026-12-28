/* SPDX-License-Identifier: GPL-3.0-only */

/* The box with the letter or the year. */

#ifndef COVER_FLOW_QUICK_SCROLL_BOX_H
#define COVER_FLOW_QUICK_SCROLL_BOX_H
#include <stdint.h>

/* Shows the box over the covers with `label`, see labels.h. */
void box_show(uint32_t label);

/* Hides the box and gives it back to the lists. */
void box_hide(void);

#endif
