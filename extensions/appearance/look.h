/* SPDX-License-Identifier: GPL-3.0-only */

/* A look is what the screen shows: Classic or a theme, in the light or dark
 * appearance, with an accent. Putting one on the screen loads the switch
 * module, streams the artwork, applies the colours and writes the settings
 * back to say what is there. */

#ifndef LOOK_H
#define LOOK_H
#include "catalog.h"
#include "menu_covers.h"
#include "rv_api.h"
#include <stdint.h>

/* A section of a theme file as its table places it: where it starts, its size
 * and its CRC-32. */
struct section {
    uint32_t offset, bytes, crc;
};

struct look {
    char id[RVT_ID_BYTES]; /* empty for Classic */
    char name[RVT_NAME_BYTES];
    uint32_t appearances; /* RVT_APPEARANCE_* bits the theme file has */
    uint32_t fonts;       /* bit FONT_REGULAR, FONT_BOLD: the fonts it has */
    int dark;
    unsigned accent;
    uint32_t header_crc; /* the header checksum word of the look's file */
    /* Where the appearance's glass is in the file; no bytes without any. */
    struct section glass;
};

enum switch_result {
    SWITCH_OK,
    SWITCH_LOAD_FAILED, /* the pack or the firmware file is unusable; nothing changed */
    SWITCH_RECOVERED,   /* a write failed; the stock light look is back */
    SWITCH_RESTORE_FAILED /* and some bitmaps could not be restored: theming is off */
};

/* What outlives a switch: the look on the screen, the bitmaps that differ
 * from stock (the pack's replacements and the tinted accent art), which of
 * those are the accent art, and whether the firmware file has been checked
 * against the resident bank this session. */
struct look_state {
    struct look active;
    uint32_t assets[BITMAP_WORDS];
    uint32_t accented[BITMAP_WORDS];
    int stock_checked;
};

extern struct look_state look_state;
const struct look *look_active(void);
/* For the Dark Mode pane of a theme with one appearance: which it has; NULL
 * when both are there. */
const char *look_appearance_note(void);

/* The pane an action came from, which is where its failure is shown. */
enum look_pane { PANE_THEME, PANE_DARK, PANE_ACCENT, PANE_FONT };

/* What the last switch could not do, or NULL; shown under `pane` only. */
const char *look_problem(enum look_pane pane);

/* Theme `id` ("" for Classic) in the current appearance with its own choices,
 * from the picker. */
void look_select(const char *id);
/* Theme `id`, or Classic in the `dark` or light appearance, with `accent`.
 * A theme other than the stored one takes the accent kept for it instead.
 * A theme whose file is missing shows Classic and says so under Theme; the
 * stored id stays, so the theme returns when its file does. The file's
 * header is read on the core's file task while the latch holds presses
 * off. The switch finishes after the read, once the progress page is still. */
void look_switch(const char *id, int dark, unsigned accent, enum look_pane pane);
/* look_switch at sunset and sunrise, without the progress page: the listener may be
 * anywhere. */
void look_switch_quietly(const char *id, int dark, unsigned accent);
/* look_switch reading on the UI task, for the look at load: the first screen
 * shows it. */
void look_switch_at_load(const char *id, int dark, unsigned accent);
/* Menu Layout and Menu Covers follow the look and their settings, after the
 * switch that still waits for its file if there is one. */
void look_follow(enum follow_cause cause);
/* Another accent on the current look. */
void look_accent(unsigned accent);
/* The fonts the Font setting and the look ask for, put on the screen: after a
 * running glyph pass or accent change, or by a switch waiting for its file when it
 * finishes.
 * Without the memory for it the fonts stay and the Font pane says so. */
void look_font(void);
/* look_font for a choice on the Font screen: the fonts change behind the progress page. */
void look_font_chosen(void);
/* A switch is writing settings; their change callbacks are its own. */
int look_busy(void);
/* The canvas roles of the pages extensions draw, NULL for the stock ones. They stay
 * the caller's and are read for as long as they are set. */
void look_colors_set(const rv_color *roles);
/* The bar shape of those pages, set with their colours. Square and not RV_OK while
 * another extension holds the look. */
int look_bar_set(uint8_t radius, uint8_t margin);
/* A restore failed this session: theming stays off until the next boot. */
int look_theming_off(void);
/* Disk mode may have replaced the firmware file and the theme file: the first
 * is checked again next switch; the second is checked now, and when it is
 * another file or gone, the index of its bitmaps for extensions goes. */
void look_volume_changed(void);
/* Every bitmap back to stock and the stock colours, before the extension unloads. */
void look_unload(void);

#endif
