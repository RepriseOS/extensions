/* SPDX-License-Identifier: GPL-3.0-only */

/* Appearance: a Settings row after Brightness opening a menu of Theme,
 * Font, Accent, Bar Corners, Glass, Dark Mode, Menu Layout, Menu Covers and Now
 * Playing Cover, whose rows other extensions anchor theirs on. A look is a pack,
 * a theme file's or Classic's from the `classic` asset: its art streamed into
 * the resident bitmaps, plus the colour roles the draw hooks map the stock
 * screens to; the core's canvases follow through ui_set_colors. The settings
 * hold the theme id, Dark Mode and the accent; whatever cannot be put on the
 * screen is written back as what is. While Dark Mode is on Auto, a minute timer
 * reads the schedule and it follows.
 *
 * This module is always loaded: the bitmap catalog, colour roles, draw hooks
 * (bound only while the look is not stock light; the cover and menu cover
 * hooks always), the index of the look's extension bitmaps and the provider
 * that reads them when the core decodes one, the Theme list and the settings.
 * Reading a theme file, deriving art and restoring stock bitmaps are in the
 * switch module. */

#include "../shared/legacy.h"
#include "catalog.h"
#include "cover_corners.h"
#include "crc.h"
#include "dark_mode.h"
#include "ext.h"
#include "assets.h"
#include "flat_cover.h"
#include "fonts.h"
#include "glass_views.h"
#include "latch.h"
#include "list_rows.h"
#include "look.h"
#include "menu_covers.h"
#include "menu_layout.h"
#include "playback_bar.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "schedule.h"
#include "services.h"
#include "style.h"
#include "theme_picker.h"
#include "tint.h"
#include <stddef.h>

rv_extension_handle self;

/* Dark Mode's Auto caption says when no time zone is set; the choice
 * screen's pane asks for it. */
static const char *auto_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return value == DARK_AUTO ? schedule_caption() : NULL;
}

static const struct rv_setting settings[] = {
    RV_SETTING_CHOICE(KEY_DARK, RV_TEXT(dark_mode, label), DARK_OFF, dark_mode_labels,
                      .captions = dark_mode_captions, .caption_text = auto_caption),
    RV_SETTING_CHOICE(KEY_ACCENT, RV_TEXT(accent, label), ACCENT_DEFAULT,
                      accent_labels),
    RV_SETTING_CHOICE(KEY_SELECTION_BAR, RV_TEXT(selection_bar, label), BAR_THEME,
                      selection_bar_labels, .captions = selection_bar_captions),
    RV_SETTING_CHOICE(KEY_MENU_LAYOUT, RV_TEXT(menu_layout, label), LAYOUT_THEME,
                      menu_layout_labels, .captions = menu_layout_captions),
    RV_SETTING_CHOICE(KEY_MENU_COVERS, RV_TEXT(menu_covers), COVERS_THEME,
                      menu_covers_labels, .captions = menu_covers_captions),
    RV_SETTING_CHOICE(KEY_NOW_PLAYING_COVER, RV_TEXT(now_playing_cover), NP_COVER_THEME,
                      now_playing_cover_labels, .captions = now_playing_cover_captions),
    RV_SETTING_CHOICE(KEY_COVER_CORNERS, RV_TEXT(cover_corners, label), CORNERS_THEME,
                      cover_corners_labels, .captions = cover_corners_captions),
    RV_SETTING_CHOICE(KEY_GLASS, RV_TEXT(glass, label), GLASS_THEME, glass_labels,
                      .captions = glass_captions),
    RV_SETTING_CHOICE(KEY_FONT, RV_TEXT(font, label), FONT_THEME, font_labels,
                      .available = fonts_available, .label_text = fonts_label,
                      .caption_text = fonts_caption),
    RV_SETTING_BOOL(KEY_AVAILABLE, 0, 1),
};

static struct rv_timer *timer; /* the minute tick while Dark Mode is on Auto */
static int zone_known;

/* In Auto, the appearance the schedule asks for; a switch in progress, or
 * one whose latch is still closed, keeps the setting and waits a minute. */
static void dark_follow(const struct schedule *s)
{
    char id[RVT_ID_BYTES];
    int night = schedule_night(s);
    if (!dark_mode_auto() || look_theming_off() || look_busy() || latch_held() ||
        night == look_active()->dark)
        return;
    memset(id, 0, sizeof id);
    rv_setting_read(self, KEY_THEME, id, sizeof id - 1);
    look_switch(id, night, (unsigned)rv_setting_get_int(self, KEY_ACCENT), PANE_DARK);
    look_follow(FOLLOW_SCHEDULE);
}

static void tick(void *arg)
{
    (void)arg;
    struct schedule s;
    schedule_read(&s);
    dark_follow(&s);
    if (zone_known != (s.state != SCHEDULE_NO_ZONE)) {
        zone_known = !zone_known;
        rv_ui_refresh(self, NULL);
    }
}

/* The minute timer while Dark Mode is on Auto. At load the extension runs inside
 * Apple's preferences load, before the browser holds the preferences object
 * that names the time zone: a read that finds no zone is tried again from the
 * event loop a second later, so the first screen already follows Auto. */
static void watch(int on)
{
    struct schedule s;
    if (on && !timer) {
        timer = rv_timer_start(self, 60 * 1000, 1, tick, NULL);
        schedule_read(&s);
        zone_known = s.state != SCHEDULE_NO_ZONE;
        if (!zone_known)
            rv_timer_start(self, 1000, 0, tick, NULL);
    }
    if (!on)
        rv_timer_cancel(self, &timer);
}

/* The stored theme in appearance `dark` with `accent` is what the screen shows. */
static int on_screen(const char *id, int dark, unsigned accent)
{
    const struct look *active = look_active();
    return !memcmp(id, active->id, RVT_ID_BYTES) && dark == active->dark &&
           accent == active->accent;
}

/* The core's former Dark Mode switch, store record DARK = DRK1, comes in once on
 * the first load as Dark Mode On; the write it makes is not a change of its own. */
static int first_load = 1, importing;

static void setting_changed(uint16_t key)
{
    char id[RVT_ID_BYTES];
    if (importing || key == KEY_FONT_FILES)
        return;
    if (key == RV_SETTING_KEY_ALL) {
        importing = 1;
        migrate_switch(self, first_load, KEY_DARK, 0x4b524144, 0x314b5244, DARK_ON,
                       DARK_OFF, RV_SETTING_TYPE_INT);
        font_own_load();
        fonts_chosen();
        importing = 0;
        if (first_load) {
            memset(id, 0, sizeof id);
            rv_setting_read(self, KEY_THEME, id, sizeof id - 1);
            fonts_boot(id);
        }
        first_load = 0;
    }
    if (key == KEY_FONT)
        fonts_chosen();
    if (key == RV_SETTING_KEY_ALL || key == KEY_DARK)
        dark_mode_set(rv_setting_get_int(self, KEY_DARK));
    watch(dark_mode_auto());
    if (look_busy())
        return;
    int dark = dark_mode_wanted();
    unsigned accent = (unsigned)rv_setting_get_int(self, KEY_ACCENT);
    switch (key) {
    case RV_SETTING_KEY_ALL:
        /* At load, and after Reset All Settings emptied the store. */
        if (!rv_setting_get_int(self, KEY_AVAILABLE) && !look_theming_off())
            rv_setting_set_int(self, KEY_AVAILABLE, 1);
        list_rows_set(rv_setting_get_int(self, KEY_SELECTION_BAR));
        playback_bar_set(rv_setting_get_int(self, KEY_SELECTION_BAR));
        menu_layout_set(rv_setting_get_int(self, KEY_MENU_LAYOUT));
        menu_covers_set(rv_setting_get_int(self, KEY_MENU_COVERS));
        cover_corners_set(rv_setting_get_int(self, KEY_COVER_CORNERS));
        flat_cover_set(rv_setting_get_int(self, KEY_NOW_PLAYING_COVER));
        glass_choose(rv_setting_get_int(self, KEY_GLASS));
        memset(id, 0, sizeof id);
        rv_setting_read(self, KEY_THEME, id, sizeof id - 1);
        if (!on_screen(id, dark, accent))
            look_switch_at_load(id, dark, accent);
        else
            look_font();
        break;
    case KEY_DARK:
        /* The stored theme, not the active one: while Classic stands in for a
         * theme whose file was missing, the ids differ and the theme is tried again. */
        memset(id, 0, sizeof id);
        rv_setting_read(self, KEY_THEME, id, sizeof id - 1);
        if (!on_screen(id, dark, accent))
            look_switch(id, dark, accent, PANE_DARK);
        break;
    case KEY_ACCENT:
        look_accent(accent);
        break;
    case KEY_SELECTION_BAR:
        list_rows_set(rv_setting_get_int(self, KEY_SELECTION_BAR));
        playback_bar_set(rv_setting_get_int(self, KEY_SELECTION_BAR));
        break;
    case KEY_MENU_LAYOUT:
        menu_layout_set(rv_setting_get_int(self, KEY_MENU_LAYOUT));
        break;
    case KEY_MENU_COVERS:
        menu_covers_set(rv_setting_get_int(self, KEY_MENU_COVERS));
        break;
    case KEY_NOW_PLAYING_COVER:
        flat_cover_set(rv_setting_get_int(self, KEY_NOW_PLAYING_COVER));
        break;
    case KEY_COVER_CORNERS:
        cover_corners_set(rv_setting_get_int(self, KEY_COVER_CORNERS));
        break;
    case KEY_GLASS:
        glass_choose(rv_setting_get_int(self, KEY_GLASS));
        break;
    case KEY_FONT:
        look_font();
        break;
    default:
        break;
    }
    look_follow(key == RV_SETTING_KEY_ALL                          ? FOLLOW_LOAD
                : key == KEY_MENU_COVERS || key == KEY_MENU_LAYOUT ? FOLLOW_ROW
                                                                   : FOLLOW_LOOK);
}

static const char *theme_caption(const struct rv_context *ctx)
{
    (void)ctx;
    const struct look *active = look_active();
    const char *problem = look_problem(PANE_THEME);
    return problem         ? problem
           : active->id[0] ? active->name
                           : rv_text(self, RV_TEXT(classic));
}

static const char *dark_pane(const struct rv_context *ctx)
{
    (void)ctx;
    return dark_mode_caption();
}

/* The row says Theme; the pane has room for the full phrase. */
static const char *accent_caption(const struct rv_context *ctx)
{
    (void)ctx;
    const char *problem = look_problem(PANE_ACCENT);
    if (problem)
        return problem;
    return rv_text(self, style_accent() == ACCENT_DEFAULT
                             ? RV_TEXT(theme_default)
                             : accent_labels[style_accent()]);
}

/* The Appearance menu: each row with its own pane caption and icon, and an id
 * other extensions anchor their rows on. */
static const struct rv_row rows[] = {
    RV_ROW_PUSH(RV_TEXT(theme), "theme", .id = "theme"),
    RV_ROW_SETTING(RV_TEXT(font, label), KEY_FONT, .id = "font"),
    RV_ROW_SETTING(RV_TEXT(accent, label), KEY_ACCENT, .id = "accent"),
    RV_ROW_SETTING(RV_TEXT(selection_bar, label), KEY_SELECTION_BAR,
                   .id = "selection-bar"),
    RV_ROW_SETTING(RV_TEXT(glass, label), KEY_GLASS, .id = "glass"),
    RV_ROW_SETTING(RV_TEXT(dark_mode, label), KEY_DARK, .id = "dark-mode"),
    RV_ROW_SETTING(RV_TEXT(menu_layout, label), KEY_MENU_LAYOUT, .id = "menu-layout"),
    RV_ROW_SETTING(RV_TEXT(menu_covers), KEY_MENU_COVERS, .id = "menu-covers"),
    RV_ROW_SETTING(RV_TEXT(now_playing_cover), KEY_NOW_PLAYING_COVER,
                   .id = "now-playing-cover"),
    RV_ROW_SETTING(RV_TEXT(cover_corners, label), KEY_COVER_CORNERS,
                   .id = "cover-corners"),
};

/* Full-width menus have no room for covers. */
static int row_available(const struct rv_context *ctx, uint32_t row)
{
    (void)ctx;
    return rows[row].key != KEY_MENU_COVERS || !menu_layout_full();
}
static const struct rv_pane panes[] = {
    {.caption_text = theme_caption, .bitmap = RV_BITMAP("settings-theme")},
    {.caption_setting = KEY_FONT, .bitmap = RV_BITMAP("settings-font")},
    {.caption_text = accent_caption, .bitmap = RV_BITMAP("settings-accent")},
    {.caption_setting = KEY_SELECTION_BAR, .bitmap = RV_BITMAP("settings-selection")},
    {.caption_setting = KEY_GLASS, .bitmap = RV_BITMAP("settings-glass")},
    {.caption_text = dark_pane, .bitmap = RV_BITMAP("settings-moon")},
    {.caption_setting = KEY_MENU_LAYOUT, .bitmap = RV_BITMAP("settings-layout")},
    {.caption_setting = KEY_MENU_COVERS, .bitmap = RV_BITMAP("settings-covers")},
    {.caption_setting = KEY_NOW_PLAYING_COVER, .bitmap = RV_BITMAP("settings-cover")},
    {.caption_setting = KEY_COVER_CORNERS, .bitmap = RV_BITMAP("settings-corners")},
};
static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("appearance", RV_TEXT(appearance), rows, panes,
                         .list.available = row_available),
    THEME_PICKER_SCREEN,
    RV_SCREEN_CHOICE("font", RV_TEXT(font, label), KEY_FONT, font_labels,
                     .bitmap = RV_BITMAP("settings-font"), .opened = font_folder_opened,
                     .closed = font_folder_closed),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_BRIGHTNESS,
                  RV_ROW_PUSH(RV_TEXT(appearance), "appearance"),
                  .pane = RV_PANE(.caption = RV_TEXT(customize_your_ipod),
                                  .bitmap = RV_BITMAP("settings-appearance")),
                  .shown_by = KEY_AVAILABLE),
};

/* No arguments: disk mode has ended, the volume, firmware file included, is
 * readable again and Apple has built its glyphs. */
static uint32_t disk_mode_exit(const void *next)
{
    font_folder_drop();
    look_volume_changed();
    look_font();
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

/* The hooks bound in every look, the Menu Covers and Now Playing Cover hooks
 * among them; the draw hooks are bound while a look is on. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_MediaArtworkProvider_GetSlotArtwork_entry,
                   menu_covers_query),
    RV_HOOK_FILTER(RV_SITE_MediaArtworkProvider_LoadShowcases_entry, menu_covers_load),
    RV_HOOK_FILTER(RV_SITE_GLAlbumArtView_Draw_slot, flat_cover_view_draw),
    RV_HOOK_FILTER(RV_SITE_AlbumArt_RendererDraw_call, flat_cover_renderer_draw),
    RV_HOOK_FILTER(RV_SITE_AlbumArt_EdgeLines_call, flat_cover_edge_lines),
    RV_HOOK_FILTER(RV_SITE_DiskModeExit_PopToMainScreen_call, disk_mode_exit),
};

/* The core stops the timer itself as the module unloads. */
static void unload(void)
{
    timer = NULL;
    look_unload();
}

static const struct main_service service = {
    .cover_curve = {COVER_CURVE_ID, cover_corners_drops, cover_corners_blend},
    .state = &look_state,
    .catalog_count = catalog_count,
    .catalog_fingerprint = catalog_fingerprint,
    .catalog_data = catalog_data,
    .catalog_size = catalog_size,
    .catalog_layout = catalog_layout,
    .catalog_argb = catalog_argb,
    .catalog_calendar_cell = catalog_calendar_cell,
    .style_set = style_set,
    .style_reset = style_reset,
    .style_set_dark = style_set_dark,
    .style_set_accent = style_set_accent,
    .tint_refresh = tint_refresh,
    .tint_note_shades = tint_note_shades,
    .style_color = style_color,
    .style_dark = style_dark,
    .style_from_theme = style_from_theme,
    .style_mono = style_mono,
    .style_accent_art_active = style_accent_art_active,
    .color_mix = color_mix,
    .tint_each_pixel = tint_each_pixel,
    .assets_reserve = assets_reserve,
    .assets_commit = assets_commit,
    .assets_drop = assets_drop,
    .glass_set = glass_set,
    .fonts_use = fonts_use,
    .fonts_file = fonts_file,
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    .unload = unload,
    .setting_changed = setting_changed,
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
