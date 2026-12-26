/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef MENU_COVERS_H
#define MENU_COVERS_H
#include "rv_api.h"

/* Menu Covers: whether the Main and Music menus show the highlighted row's
 * cover. The setting is Theme (what the look says; stock shows them), On or
 * Off. */
enum { COVERS_THEME, COVERS_ON, COVERS_OFF };

extern const rv_text_id menu_covers_labels[3];
extern const rv_text_id menu_covers_captions[3];
void menu_covers_set(int choice);
int menu_covers_enabled(void);
/* (provider, slot): the artwork lookup the menus make; 0 hides the cover. */
uint32_t menu_covers_query(uint32_t provider, uint32_t slot, const void *next);
/* (provider): MediaArtworkProvider_LoadShowcases; with covers off, slot 0
 * gets no albums and no blocks. Full-width menus show no covers and do the same. */
uint32_t menu_covers_load(uint32_t provider, const void *next);

/* What changed the look or the setting, for menu_covers_follow. */
enum follow_cause {
    FOLLOW_LOAD,     /* the settings as loaded, or Reset All Settings */
    FOLLOW_ROW,      /* the Menu Covers or Menu Layout row */
    FOLLOW_LOOK,     /* a theme or Dark Mode choice */
    FOLLOW_SCHEDULE, /* Dark Mode on Auto following the schedule */
};

/* After the setting or the look changed: covers turned off free the audio
 * showcase. Full-width menus keep it until the next load. Covers that lost it
 * come back with a library load. The two rows and a look offer a reload. Every
 * switch on also reloads once the main menu sits idle. */
void menu_covers_follow(enum follow_cause cause);

#endif
