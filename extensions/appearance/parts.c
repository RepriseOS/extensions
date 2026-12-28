/* SPDX-License-Identifier: GPL-3.0-only */

#include "parts.h"
#include "corner.h"
#include "cover_corners.h"
#include "../shared/drive.h"
#include "ext.h"
#include "glass_views.h"
#include "list_rows.h"
#include "menu_layout.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "style.h"
#include <stddef.h>

/* A bit for each module that was wanted. Hooks of the others were never bound. */
static unsigned in_use;
/* A bit for each module that is wanted now and did not load. */
static unsigned failed;
static rv_text_id failure; /* why the last one did not */

/* The core gives no reason. It refuses the modules of a package file that a computer
 * has replaced, until the iPod restarts. */
static void note_failure(void)
{
    enum { MODULE_BYTES = 40 << 10 }; /* more than any module takes */

    void *room = rv_alloc(self, MODULE_BYTES);
    failure = room ? RV_TEXT(problem, restart) : RV_TEXT(problem, not_enough_memory);
    if (room)
        rv_free(self, room);
}

const void *part_borrow(unsigned module)
{
    const void *service = rv_module_service(self, module);
    if (service)
        return service;
    if (rv_module_load(self, module) == RV_OK)
        return rv_module_service(self, module);
    note_failure();
    return NULL;
}

void part_return(unsigned module)
{
    if (!(in_use & 1u << module))
        rv_module_unload(self, module);
}

rv_text_id part_failure(void)
{
    return failure;
}

int parts_missing(void)
{
    return failed != 0;
}

/* The caption of `value` in the setting `key`, whose module is not there. */
static const char *trouble_of(unsigned module, uint16_t key, uint32_t value)
{
    return failed & 1u << module && value == (uint32_t)rv_setting_int_get(self, key)
               ? rv_text(self, failure)
               : NULL;
}

const void *part(unsigned module, int wanted)
{
    failed &= ~(1u << module);
    if (!wanted)
        return in_use & 1u << module ? rv_module_service(self, module) : NULL;
    in_use |= 1u << module;
    const void *service = part_borrow(module);
    if (!service)
        failed |= 1u << module;
    return service;
}

/* Goes on until there is a file. */
static int note_file(const char *entry, int is_folder, void *arg)
{
    (void)entry;
    *(int *)arg |= !is_folder;
    return is_folder;
}

int folder_has_files(const char *folder)
{
    int any = 0;
    rv_file_list(self, folder, note_file, &any);
    return any;
}

/* What a setting can ask for. The switch module loads for each switch. Another font and
 * the files of a folder are read from the disk themselves. */
static const uint8_t by_setting[] = {THEMED_MODULE, CORNERS_MODULE, ROWS_MODULE,
                                     GLASS_MODULE, LAYOUT_MODULE};

void parts_load(void)
{
    if (drive_is_flash())
        return;
    for (unsigned i = 0; i < RV_COUNT(by_setting); i++)
        part(by_setting[i], 1);
}

/* A flash disk that sleeps takes a while too. The Appearance menu wakes it with a read
 * that the screen does not wait for, then loads the modules one by one. It starts once
 * the menu has slid in. A setting changed in the menu finds its module there. */
enum { SLID_IN_MS = 400, NEXT_PART_MS = 40, PARTS_KEPT_MS = 2000 };

/* Less than a sector can come from the firmware's sector cache, with the disk still
 * asleep. */
enum { WAKE_BYTES = 4096 };

/* The firmware keeps the last blocks of this size it read. Each wake reads another one,
 * so that it reaches the disk. */
enum { WAKE_STEP = 32 * 1024 };

static struct wake {
    struct rv_file *file;
    int menu;           /* for the open menu */
    void (*then)(void); /* for a change that waits, or NULL */
    uint8_t read[WAKE_BYTES];
} *wake;
static struct rv_timer *next_part, *letting_go;

static unsigned tried; /* how many of by_setting had their turn */

static void load_next(void *arg)
{
    (void)arg;
    next_part = NULL;
    while (tried < RV_COUNT(by_setting)) {
        unsigned module = by_setting[tried++];
        if (rv_module_service(self, module))
            continue;
        if (part_borrow(module) && failed & 1u << module) {
            /* A setting has waited for it since it did not load. */
            look_follow(FOLLOW_LOOK);
            rv_ui_refresh(self, NULL);
            rv_ui_redraw(self);
        }
        next_part = rv_timer_start(self, NEXT_PART_MS, load_next, NULL);
        return;
    }
}

static void wake_end(void)
{
    rv_file_close(self, wake->file);
    rv_free(self, wake);
    wake = NULL;
}

static int wake_read(void *arg)
{
    struct wake *w = arg;
    uint32_t got;
    return rv_file_read(self, w->file, w->read, sizeof w->read, &got);
}

static void woken(void *arg, int result)
{
    int menu = wake->menu;
    void (*then)(void) = wake->then;
    (void)arg, (void)result;
    wake_end();
    tried = 0;
    if (then)
        then();
    if (menu)
        load_next(NULL);
}

int disk_ours(void)
{
    return !App || RV_FIELD(App, App_disk_mode_state, uint8_t) == DiskModeState_Idle;
}

/* 0 when no read could start. */
static int wake_start(void)
{
    static const struct look classic;
    static uint32_t at;
    uint32_t bytes = 0;
    if (wake)
        return 1;
    if (!disk_ours())
        return 0;
    if (!(wake = rv_alloc(self, sizeof *wake)))
        return 0;
    wake->menu = 0;
    wake->then = NULL;
    if (!look_file_open(&classic, &wake->file)) {
        rv_free(self, wake);
        wake = NULL;
        return 0;
    }
    at += WAKE_STEP;
    if (rv_file_size(self, wake->file, &bytes) != RV_OK || at + WAKE_BYTES > bytes)
        at = 0;
    if (rv_file_seek(self, wake->file, at) != RV_OK ||
        rv_file_async(self, RV_FILE_WHEN_NOW, wake_read, woken, wake) != RV_OK)
        wake_end();
    return wake != NULL;
}

static void wake_begin(void *arg)
{
    (void)arg;
    next_part = NULL;
    if (wake_start())
        wake->menu = 1;
}

int disk_wake(void (*then)(void))
{
    if (!wake_start())
        return 0;
    wake->then = then;
    return 1;
}

void parts_opened(const struct rv_context *ctx)
{
    int missing = 0;
    (void)ctx;
    rv_timer_stop(self, &letting_go);
    for (unsigned i = 0; i < RV_COUNT(by_setting); i++)
        missing |= !rv_module_service(self, by_setting[i]);
    if (wake)
        wake->menu = 1;
    else if (missing && !next_part)
        next_part = rv_timer_start(self, SLID_IN_MS, wake_begin, NULL);
}

static void leave(void *arg)
{
    (void)arg;
    letting_go = NULL;
    for (unsigned i = 0; i < RV_COUNT(by_setting); i++)
        part_return(by_setting[i]);
}

void parts_closed(const struct rv_context *ctx)
{
    (void)ctx;
    /* The file stays open until its read is through: giving that up waits for it. */
    if (wake)
        wake->menu = 0;
    rv_timer_stop(self, &next_part);
    if (!letting_go)
        letting_go = rv_timer_start(self, PARTS_KEPT_MS, leave, NULL);
}

/* The colours of a look */

static const struct themed_service *themed;

const struct themed_service *themed_part(void)
{
    return themed;
}

const struct themed_service *themed_load(void)
{
    if (!themed && (themed = part(THEMED_MODULE, 1))) {
        main_table.style_color = themed->style_color;
        main_table.background = themed->background;
    }
    return themed;
}

/* Cover Corners */

enum { ROUNDED_COVER = 12, EASED_COVER = RVT_COVER_RADIUS_MAX - ROUND_STEPS };

const rv_text_id cover_corners_labels[CORNERS] = {
    RV_TEXT(theme), RV_TEXT(cover_corners, square), RV_TEXT(cover_corners, rounded)};
const rv_text_id cover_corners_captions[CORNERS] = {RV_TEXT(covers, use_theme_default),
                                                    RV_TEXT(cover_corners, places),
                                                    RV_TEXT(cover_corners, places)};
static int corners_choice; /* the setting */

const char *cover_corners_trouble(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return trouble_of(CORNERS_MODULE, KEY_COVER_CORNERS, value);
}

void cover_corners_set(int choice)
{
    corners_choice = choice;
}

int cover_corners_radius(void)
{
    if (corners_choice == CORNERS_THEME)
        return style_cover_radius();
    return corners_choice == CORNERS_ROUNDED ? ROUNDED_COVER : 0;
}

/* How many of ROUND_STEPS parts of the curve are a circle. An eased curve keeps its
 * corners at any reach. From EASED_COVER on it turns into a circle, up to a round
 * cover at half its side. */
int cover_corners_round(void)
{
    int past = cover_corners_radius() - EASED_COVER;
    return past > 0 ? past : 0;
}

int cover_corners_reach(void)
{
    int reach_px = (cover_corners_radius() * 71 + 25) / 50;
    return reach_px < COVER_SIDE / 2 ? reach_px : COVER_SIDE / 2;
}

static const struct corners_service *corners;

void cover_corners_follow(void)
{
    int reach = cover_corners_reach();
    corners = part(CORNERS_MODULE, reach);
    if (!corners)
        return;
    main_table.cover_curve = corners->curve;
    corners->follow(reach, cover_corners_round());
}

int cover_corners_smooth(void *buffer)
{
    const uint16_t *drops = main_table.cover_curve.drops();
    if (drops)
        corners->smooth_lines(RV_FIELD(buffer, PixelBuffer_pixels, uint16_t *), drops);
    return drops != NULL;
}

/* Bar Corners */

enum {
    ROUNDED_BAR = 6,
    PILL_BAR = 11,
    ROUNDED_PLAYBACK = 5,
    PILL_PLAYBACK = RVT_PLAYBACK_RADIUS_MAX, /* at most half the bar's height is used */
};

const rv_text_id selection_bar_labels[BARS] = {
    RV_TEXT(theme), RV_TEXT(selection_bar, square), RV_TEXT(selection_bar, rounded),
    RV_TEXT(selection_bar, pill)};
const rv_text_id selection_bar_captions[BARS] = {
    RV_TEXT(covers, use_theme_default), RV_TEXT(selection_bar, places),
    RV_TEXT(selection_bar, places), RV_TEXT(selection_bar, places)};
static int bar_choice; /* the setting */
static const struct rows_service *rows;

const char *selection_bar_trouble(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return trouble_of(ROWS_MODULE, KEY_SELECTION_BAR, value);
}

void list_rows_set(int choice)
{
    bar_choice = choice;
}

/* The curve of a picture inside the bar's, a few pixels further in. */
static int picture_radius_in(int radius)
{
    int tall = radius > ROWS_TALL_RADIUS_MAX ? ROWS_TALL_RADIUS_MAX : radius;
    int inside = tall - ROWS_PICTURE_INSET, least = radius < 4 ? radius : 4;
    return inside > least ? inside : least;
}

void list_rows_follow(void)
{
    static const uint8_t own[BARS][2] = {
        [BAR_ROUNDED] = {ROUNDED_BAR, ROUNDED_PLAYBACK},
        [BAR_PILL] = {PILL_BAR, PILL_PLAYBACK}};
    int theme = bar_choice == BAR_THEME;
    const uint8_t *radii = own[(unsigned)bar_choice < BARS ? bar_choice : BAR_SQUARE];
    int radius = theme ? style_selection_radius() : radii[0];
    int playback = theme ? style_playback_radius() : radii[1];
    int pictures = picture_radius_in(radius);
    if (theme && style_artwork_radius() >= 0)
        pictures = style_artwork_radius();
    rows = part(ROWS_MODULE, radius || playback);
    if (rows)
        rows->follow(radius, pictures, playback, glass_pane_of_bar());
}

void list_rows_restore(void)
{
    if (rows)
        rows->restore();
}

/* Glass */

const rv_text_id glass_labels[GLASS_CHOICES] = {RV_TEXT(theme), RV_TEXT_STOCK(on),
                                                RV_TEXT_STOCK(off)};
const rv_text_id glass_captions[GLASS_CHOICES] = {RV_TEXT(covers, use_theme_default),
                                                  RV_TEXT(glass, every_theme),
                                                  RV_TEXT(glass, no_panes)};
static uint8_t glass_of_look[RVT_GLASS_BYTES]; /* all zero without glass */
static int glass_choice;                       /* the setting */

const char *glass_trouble(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return trouble_of(GLASS_MODULE, KEY_GLASS, value);
}

void glass_set(const uint8_t *section)
{
    if (section)
        memcpy(glass_of_look, section, sizeof glass_of_look);
    else
        memset(glass_of_look, 0, sizeof glass_of_look);
}

void glass_choose(int choice)
{
    glass_choice = choice;
}

const uint8_t *glass_pane_of_bar(void)
{
    return glass_of_look[0] & 1u << RVT_GLASS_SELECTION_BAR
               ? glass_of_look + RVT_GLASS_PANES +
                     RVT_GLASS_SELECTION_BAR * RVT_GLASS_PANE_BYTES
               : NULL;
}

void glass_follow(void)
{
    int wanted = glass_choice == GLASS_ON ||
                 (glass_choice == GLASS_THEME &&
                  glass_of_look[0] & ~(1u << RVT_GLASS_SELECTION_BAR));
    const struct glass_service *glass = part(GLASS_MODULE, wanted);
    int held = glass && glass->follow(glass_choice, glass_of_look);
    style_state->glass_holds = held ? glass->holds : NULL;
}

/* Menu Layout */

const rv_text_id menu_layout_labels[3] = {RV_TEXT(theme), RV_TEXT(menu_layout, split),
                                          RV_TEXT(menu_layout, full_width)};
const rv_text_id menu_layout_captions[3] = {RV_TEXT(covers, use_theme_default),
                                            RV_TEXT(menu_layout, list_and_preview),
                                            RV_TEXT(menu_layout, list_only)};
static int layout_choice; /* the setting */
static int layout_full;

const char *menu_layout_trouble(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return trouble_of(LAYOUT_MODULE, KEY_MENU_LAYOUT, value);
}

void menu_layout_set(int choice)
{
    layout_choice = choice;
}

int menu_layout_full(void)
{
    return layout_full;
}

void menu_layout_follow(void)
{
    int wanted = layout_choice == LAYOUT_THEME
                     ? !!(style_flags() & RVT_FLAG_FULL_WIDTH_MENUS)
                     : layout_choice == LAYOUT_FULL;
    const struct layout_service *layout = part(LAYOUT_MODULE, wanted);
    int full = layout && layout->follow(wanted);
    if (full == layout_full)
        return;
    layout_full = full;
    rv_ui_refresh(self, "appearance"); /* the Menu Covers row comes or goes */
}
