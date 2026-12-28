/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef MENU_LAYOUT_H
#define MENU_LAYOUT_H
#include "rv_api.h"

/* Menu Layout: whether the menus keep their pane or their list takes the
 * whole screen. The setting is Theme (what the look says; stock is split),
 * Split or Full. */
enum { LAYOUT_THEME, LAYOUT_SPLIT, LAYOUT_FULL };

extern const rv_text_id menu_layout_labels[3];
extern const rv_text_id menu_layout_captions[3];
/* The caption of the setting while its module did not load, or NULL. */
const char *menu_layout_trouble(const struct rv_context *ctx, uint32_t value);
void menu_layout_set(int choice);
/* 1 while the menus are full width. */
int menu_layout_full(void);
/* After the setting or the look changed: binds or unbinds the hooks. The next
 * layout shown takes the new width. */
void menu_layout_follow(void);

/* The layout module, as layout_service describes. */
int full_menus_follow(int full);

#endif
