/* SPDX-License-Identifier: GPL-3.0-only */

#include "choices.h"
#include "cover_corners.h"
#include "crc.h"
#include "ext.h"
#include "flat_cover.h"
#include "fonts.h"
#include "glass_views.h"
#include "list_rows.h"
#include "menu_covers.h"
#include "menu_layout.h"
#include "playback_bar.h"
#include "rv_libc.h"
#include "style.h"
#include <stddef.h>

/* The settings a record holds, a byte each. A new one goes at the end: a
 * record from before it reads as Theme. */
static const uint8_t choice_keys[] = {
    /* first: choices_accent */
    KEY_ACCENT,      KEY_FONT,        KEY_SELECTION_BAR,     KEY_GLASS,
    KEY_MENU_LAYOUT, KEY_MENU_COVERS, KEY_NOW_PLAYING_COVER, KEY_COVER_CORNERS,
};
_Static_assert(!ACCENT_DEFAULT && !FONT_THEME && !BAR_THEME && !GLASS_THEME &&
                   !LAYOUT_THEME && !COVERS_THEME && !NP_COVER_THEME && !CORNERS_THEME,
               "0 is Theme");
_Static_assert(sizeof choice_keys == CHOICES_KEPT, "one value each");
_Static_assert(FONT_OWN < 256, "fits a byte");

struct record {
    char id[RVT_ID_BYTES]; /* zero-padded; "classic" for Classic, no theme's id */
    uint8_t values[CHOICES_KEPT];
};

/* A record's setting is KEY_CHOICES plus a slot from the id's checksum, or one
 * of the next when other themes hold it. The setting at the same slot from
 * KEY_CHOICES_FONT on is the theme's KEY_FONT_FILES. */
#define SLOTS 0x4000u
#define TRIES 4u

/* The slot of theme `id` with its record in `r`, all Theme when *found is 0;
 * SLOTS when other themes hold every slot tried. */
static uint32_t record_find(const char *id, struct record *r, int *found)
{
    char name[RVT_ID_BYTES] = "classic";
    if (id[0])
        memcpy(name, id, sizeof name);
    uint32_t first = ~crc32_update(0xffffffff, name, sizeof name);
    *found = 0;
    for (uint32_t i = 0; i < TRIES; i++) {
        uint32_t slot = (first + i) % SLOTS;
        memset(r, 0, sizeof *r);
        uint32_t bytes =
            rv_setting_read(self, (uint16_t)(KEY_CHOICES + slot), r, sizeof *r);
        *found = bytes >= sizeof r->id && !memcmp(r->id, name, sizeof name);
        if (*found)
            return slot;
        if (!bytes) {
            memcpy(r->id, name, sizeof name);
            return slot;
        }
    }
    memset(r, 0, sizeof *r);
    return SLOTS;
}

unsigned choices_accent(const char *id)
{
    struct record r;
    int found;
    record_find(id, &r, &found);
    return r.values[0] < ACCENTS ? r.values[0] : ACCENT_DEFAULT;
}

void choices_read(struct choices *out)
{
    for (unsigned i = 0; i < CHOICES_KEPT; i++)
        out->values[i] = (uint8_t)rv_setting_int_get(self, choice_keys[i]);
    out->font_bytes =
        (uint8_t)rv_setting_read(self, KEY_FONT_FILES, out->font, sizeof out->font);
}

/* A theme that never left Theme gets no record. */
static void save(const char *id, const struct choices *from)
{
    struct record r;
    int found, chosen = 0;
    uint32_t slot = record_find(id, &r, &found);
    for (unsigned i = 0; i < CHOICES_KEPT; i++)
        chosen |= from->values[i];
    if (!found && !chosen)
        return;
    memcpy(r.values, from->values, sizeof r.values);
    if (slot == SLOTS ||
        rv_setting_write(self, (uint16_t)(KEY_CHOICES + slot), RV_SETTING_TYPE_BLOB, &r,
                         sizeof r) != RV_OK ||
        ((found || from->font_bytes) &&
         rv_setting_write(self, (uint16_t)(KEY_CHOICES_FONT + slot),
                          RV_SETTING_TYPE_BLOB, from->font, from->font_bytes) != RV_OK))
        rv_log_error(self, "choices for theme %s not kept", r.id);
}

static void load(const char *id)
{
    struct record r;
    uint8_t font[255];
    int found;
    uint32_t bytes = 0, slot = record_find(id, &r, &found);
    if (found)
        bytes = rv_setting_read(self, (uint16_t)(KEY_CHOICES_FONT + slot), font,
                                sizeof font);
    /* The font's files first: the Font setting's value shows only with them. */
    rv_setting_write(self, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, font, bytes);
    font_own_load();
    font_folder_restart(); /* a list that is still there marks the font before */
    for (unsigned i = 0; i < CHOICES_KEPT; i++)
        rv_setting_int_set(self, choice_keys[i], r.values[i]);
    fonts_chosen();
}

void choices_swap(const char *from, const struct choices *kept, const char *to)
{
    save(from, kept);
    load(to);
    choices_apply();
}

void choices_apply(void)
{
    list_rows_set(rv_setting_int_get(self, KEY_SELECTION_BAR));
    playback_bar_set(rv_setting_int_get(self, KEY_SELECTION_BAR));
    glass_choose(rv_setting_int_get(self, KEY_GLASS));
    menu_layout_set(rv_setting_int_get(self, KEY_MENU_LAYOUT));
    menu_covers_set(rv_setting_int_get(self, KEY_MENU_COVERS));
    flat_cover_set(rv_setting_int_get(self, KEY_NOW_PLAYING_COVER));
    cover_corners_set(rv_setting_int_get(self, KEY_COVER_CORNERS));
}
