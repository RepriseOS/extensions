/* SPDX-License-Identifier: GPL-3.0-only */

/* The tables the modules call each other through (modules share no symbols). `main`
 * publishes main_service for as long as the extension is loaded. `switch` publishes
 * switch_service between main's module_load and module_unload of it. The other modules
 * draw or read what only some looks and settings need: main loads one when it is
 * wanted first, see parts.h. */

#ifndef SERVICES_H
#define SERVICES_H
#include "catalog.h"
#include "assets.h"
#include "../shared/cover_curve.h"
#include "look.h"
#include "rv_api.h"
#include "rvt.h"
#include "style.h"
#include "theme.h"
#include <stdint.h>

/* The modules by their index in the manifest. */
enum {
    SWITCH_MODULE = 1,
    THEMED_MODULE,
    CORNERS_MODULE,
    ROWS_MODULE,
    GLASS_MODULE,
    LAYOUT_MODULE,
    FONTS_MODULE,
    FOLDER_MODULE,
};

struct themed_service;

struct main_service {
    /* First: other extensions read it. It draws square corners until the corners module
     * is there. */
    struct cover_curve_service cover_curve;
    struct look_state *state;
    struct style_state *style;
    /* A role's colour: Apple's until the themed module is there. */
    const uint8_t *(*style_color)(enum rvt_role role);
    /* The colour behind Cover Flow and album art, four bytes. */
    void (*background)(uint8_t *rgba);
    void *(*cover_view)(void); /* flat_cover_view */
    void (*glass_set)(const uint8_t *section);
    void (*pages_colors)(const rv_color *roles);      /* look_colors_set */
    int (*pages_bar)(uint8_t radius, uint8_t margin); /* look_bar_set */
    /* The themed module's table, NULL without the memory to load it. */
    const struct themed_service *(*themed)(void);
    const char *const *font_bundled;
    void (*fonts_use)(const char *id);
    int (*fonts_file)(const char *path);
    int (*fonts_settled)(void);
};

struct switch_service {
    /* Streams the pack at `pack` out of `file` (a theme file or the classic
     * asset, its header checked and summed in look->header_crc) into
     * the resident bitmaps, restores what the previous look changed and this
     * one leaves alone, applies the colours and tints the stock accent art. A failure after the first write
     * restores everything and returns to the stock light look. */
    enum switch_result (*apply)(struct rv_file *file, const struct look *look,
                                const struct section *pack);
    /* Another accent for the current look: the accent art is restored and
     * tinted again; no pack is read. */
    enum switch_result (*accent)(unsigned accent);
    /* Puts every bitmap back and forgets the look. */
    void (*restore_all)(void);
    /* Draws the fonts of source `id`, Helvetica for "": Apple's fonts on the
     * Helvetica files close, reopen on the other file and build the
     * characters they had again, and the views measure their text again.
     * 0 without the memory to note those characters, and the fonts stay as
     * they are; 0 as well when a font did not reopen, and Helvetica draws.
     * NULL draws Helvetica whatever the memory, for unload. Runs on the UI
     * task. */
    int (*fonts)(const char *id);
    /* The same in steps, for a screen that stays alive meanwhile: fonts_begin, then
     * fonts_step until it returns FONTS_DONE or FONTS_FAILED. The module stays loaded
     * until then. A step needs fonts_settled. */
    void (*fonts_begin)(const char *id);
    int (*fonts_step)(void);
    /* How much of that work is done, in percent. */
    uint32_t (*fonts_percent)(void);
};

enum { FONTS_DONE, FONTS_FAILED, FONTS_MORE };

/* What themed_service.follow could not do. */
enum { THEMED_ASSETS_HELD = 1, THEMED_NO_MEMORY = 2 };

/* The colours and artwork of a look: the catalog, the draw hooks and theme files. It
 * is there from the first switch on, before the switch module. */
struct themed_service {
    uint32_t (*catalog_count)(void);
    uint8_t *(*catalog_data)(uint32_t index);
    uint32_t (*catalog_size)(uint32_t index);
    int (*catalog_layout)(uint32_t index, struct layout *b);
    uint8_t *(*catalog_argb)(uint32_t index, uint32_t *width, uint32_t *height,
                             uint32_t *stride);
    uint32_t (*catalog_calendar_cell)(unsigned place);
    void (*style_set)(const uint8_t *prefix, int theme);
    void (*tint_refresh)(void);
    void (*tint_note_shades)(const uint8_t *tints);
    const uint8_t *(*style_color)(enum rvt_role role);
    void (*color_mix)(uint8_t out[4], const uint8_t *from, const uint8_t *to,
                      unsigned weight);
    void (*tint_each_pixel)(uint32_t index,
                            void (*fn)(uint8_t *bgra, const uint8_t *color),
                            const uint8_t *color);
    struct asset_entry *(*assets_reserve)(uint32_t count);
    void (*assets_commit)(void);
    void (*assets_drop)(void);

    void (*background)(uint8_t *rgba); /* render_background */
    void (*view)(void *view);          /* cover_background_view */
    void (*before)(void);              /* before a look repaints the artwork */
    /* The canvas colours, the draw hooks, the cached drawings and the bitmaps for
     * extensions follow the look; the THEMED_ bits of what failed. */
    unsigned (*follow)(void);
    void (*restore)(void); /* the stock look, for unload */
    /* The volume was away: the index of the look's bitmaps for extensions goes when
     * its file is another one. */
    void (*volume_changed)(void);

    enum theme_result (*theme_open)(const char *id, int dark, struct rv_file **file,
                                    struct look *look, struct section *pack);
    enum theme_result (*theme_header)(const uint8_t *header, const char *id, int dark,
                                      struct look *look, struct section *pack);
    int (*pack_place)(struct rv_file *file, struct look *look, struct section *pack);
    int (*header_place)(const uint8_t *header, struct look *look, struct section *pack);
    uint32_t (*theme_count)(void);
    uint32_t (*theme_scan)(struct theme_entry *out, uint32_t capacity, int *overflow);
    int (*theme_font)(const char *id, uint32_t font, uint8_t *header,
                      struct rv_file **file, struct section *place,
                      const char **family);
};

/* Round covers in space. */
struct corners_service {
    struct cover_curve_service curve;
    /* Binds the hooks for covers with corners of `reach`, cover_corners_round `round`,
     * or unbinds them for 0. */
    void (*follow)(int reach, int round);
    void (*smooth_lines)(uint16_t *pixels, const uint16_t *drops);
};

/* Round selection bars, the pictures beside them and the bar of Now Playing. */
struct rows_service {
    /* `glass` is the pane of the selection bar or NULL. A radius of 0 is Apple's. */
    void (*follow)(int radius, int pictures, int playback, const uint8_t *glass);
    void (*restore)(void);
};

struct glass_service {
    /* Draws the panes that `choice` makes of `theme`, the glass section of the look.
     * 1 while a view can lie on glass, which `holds` tells. */
    int (*follow)(int choice, const uint8_t *theme);
    int (*holds)(const void *view);
};

struct layout_service {
    /* 1 while the menus are full width. */
    int (*follow)(int wanted);
};

struct fonts_service {
    void (*use)(const char *id); /* fonts_use */
    int (*drawn)(const char *id);
    int (*streamed)(void);
    int (*missing)(const char *id); /* a font of source `id` did not open */
    /* Reads the file of font `font` into memory, off the UI task, so that building
     * its glyphs does not read the disk; `ready` follows on the UI task. 0 when it stays
     * on the disk: for Helvetica, a large file and with little memory left. */
    int (*hold)(const char *id, int font, void (*ready)(void));
    void (*release)(void);
};

/* The families of the font folder. */
struct folder_service {
    /* Reads the folder a file at a time, then calls `listed`. */
    void (*read)(void (*listed)(void));
    void (*drop)(void);
    /* The family of listed font `at`, the chosen one left out; NULL past the last.
     * `usable` says whether the iPod can draw with it. */
    const char *(*name)(uint32_t at, int *usable);
    /* Listed font `at` becomes the chosen one, with its family in `name` and its source
     * in `source`; 0 when the iPod cannot use it. */
    int (*choose)(uint32_t at, char *name, char *source);
    /* The font of source `own` is the chosen one, "" for none. 1 when a bold file came
     * since, with the source of both in `source`. */
    int (*find)(const char *own, char *source);
    /* The name of theme `id`'s regular font in `out`, which holds RVT_NAME_BYTES; 0
     * when the font or its name is missing. A theme that names a bundled font puts it
     * in `family`. */
    int (*theme_font_name)(const char *id, char *out, const char **family);
};

/* main's table, fetched by a module's entry. */
extern const struct main_service *main_module;

#endif
