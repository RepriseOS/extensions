/* SPDX-License-Identifier: GPL-3.0-only */

/* Night Shift: a Settings row, Auto, On or Off, in the Appearance menu after
 * Dark Mode while that extension runs, after Brightness otherwise. While it is
 * on Auto it reads the schedule every minute and the warmth follows it. */

#include "ext.h"
#include "night_shift.h"
#include "rv_api.h"
#include "rv_events.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "schedule.h"
#include <stddef.h>

rv_extension_handle self;

enum { MODE = 1 };

/* Auto's caption says when no time zone is set; the choice screen's pane
 * asks for it. */
static const char *auto_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return value == NIGHT_SHIFT_AUTO ? schedule_caption() : NULL;
}

static const struct rv_setting settings[] = {
    RV_SETTING_CHOICE(MODE, RV_TEXT(night_shift), NIGHT_SHIFT_OFF, night_shift_labels,
                      .captions = night_shift_captions, .caption_text = auto_caption),
};

static int zone_known;

static void event(uint32_t event, uint32_t value)
{
    (void)event;
    (void)value;
    struct schedule s;
    schedule_read(&s);
    night_shift_follow(&s);
    if (zone_known != (s.state != SCHEDULE_NO_ZONE)) {
        zone_known = !zone_known;
        rv_ui_refresh(self, NULL);
    }
}

/* The core loads this module inside Apple's preferences load, before the browser
 * holds the preferences object that names the time zone. */
static void ready(void)
{
    if (rv_setting_int_get(self, MODE) == NIGHT_SHIFT_AUTO)
        event(RV_EVENT_MINUTE, 0);
}

/* The minute event while on Auto. */
static void watch(int on)
{
    struct schedule s;
    if (on) {
        schedule_read(&s);
        zone_known = s.state != SCHEDULE_NO_ZONE;
    }
    rv_event_listen(self, RV_EVENT_BIT(RV_EVENT_MINUTE), on);
}

static void setting_changed(uint16_t key)
{
    if (key != RV_SETTING_KEY_ALL && key != MODE)
        return;
    int mode = rv_setting_int_get(self, MODE);
    night_shift_set(mode);
    watch(mode == NIGHT_SHIFT_AUTO);
}

static const char *pane_caption(const struct rv_context *ctx)
{
    (void)ctx;
    return night_shift_caption();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_DisplayPipe_Init_SetGammaTables_call,
                   night_shift_init_gamma),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_BRIGHTNESS,
                  RV_ROW_SETTING(RV_TEXT(night_shift), MODE),
                  .pane = RV_PANE(.caption_text = pane_caption,
                                  .bitmap = RV_BITMAP("settings-night-shift")),
                  .host = "appearance", .host_screen = "appearance",
                  .host_after = "dark-mode"),
};

RV_DESCRIPTOR(extension, RV_HOOKS(hooks), RV_SETTINGS(settings),
              .unload = night_shift_stop, .setting_changed = setting_changed,
              .event = event, .ready = ready, RV_ENTRIES(entries));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
