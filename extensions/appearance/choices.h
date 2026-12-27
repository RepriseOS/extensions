/* SPDX-License-Identifier: GPL-3.0-only */

/* Every setting with a Theme value is kept for each theme, Classic included.
 * The settings hold the choices of the stored theme. A record for each other
 * theme holds its choices until it is stored again. */

#ifndef CHOICES_H
#define CHOICES_H
#include <stdint.h>

enum { CHOICES_KEPT = 8 };

/* The choices as the settings hold them. */
struct choices {
    uint8_t values[CHOICES_KEPT];  /* in the order of choices.c */
    uint8_t font_bytes, font[255]; /* KEY_FONT_FILES */
};

void choices_read(struct choices *out);

/* Theme `id`'s accent in its record; ACCENT_DEFAULT without one. */
unsigned choices_accent(const char *id);
/* The stored theme changes from `from` to `to`: `kept` goes into the record of
 * the first and the settings take the choices of the second, Theme throughout without a
 * record. The font choice follows. Ids are RVT_ID_BYTES, zero-padded. The
 * settings' change callbacks are the caller's to ignore. */
void choices_swap(const char *from, const struct choices *kept, const char *to);
/* The settings that apply without a switch, handed to their features.
 * look_follow puts them on the screen. */
void choices_apply(void);

#endif
