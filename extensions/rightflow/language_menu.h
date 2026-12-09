/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef RIGHTFLOW_LANGUAGE_MENU_H
#define RIGHTFLOW_LANGUAGE_MENU_H

#include "rv_api.h"

/* Add the persistent language preference and its Settings screen to a descriptor. */
void rightflow_language_menu_init(struct rv_descriptor *descriptor);

/* Read the desired Hebrew setting. The caller may snapshot this at startup and
 * from setting_changed(RV_SETTING_KEY_ALL), applying it after the next restart. */
int rightflow_hebrew_enabled(rv_extension_handle self);

#endif
