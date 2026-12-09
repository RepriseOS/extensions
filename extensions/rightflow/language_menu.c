/* SPDX-License-Identifier: GPL-3.0-only */

#include "language_menu.h"

#include "rv_menus.h"
#include "rv_ui.h"

enum { RIGHTFLOW_SETTING_HEBREW = 0x5246 };

static rv_text_id language_labels[] = {RV_TEXT(hebrew)};

static const struct rv_setting language_settings[] = {
    RV_SETTING_MULTI(RIGHTFLOW_SETTING_HEBREW, RV_TEXT(languages), 1, language_labels),
};

static const struct rv_row rightflow_rows[] = {
    RV_ROW_SETTING(RV_TEXT(languages), RIGHTFLOW_SETTING_HEBREW),
    RV_ROW_INFO(RV_TEXT(restart_to_apply), NULL),
};

static const struct rv_screen language_screens[] = {
    RV_SCREEN_LIST("rightflow-settings", RV_TEXT(rightflow), rightflow_rows),
};

static const struct rv_menu_entry language_entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LEGAL,
                  RV_ROW_PUSH(RV_TEXT(rightflow), "rightflow-settings")),
};

void rightflow_language_menu_init(struct rv_descriptor *descriptor)
{
    if (!descriptor)
        return;

    descriptor->settings = language_settings;
    descriptor->setting_count = RV_COUNT(language_settings);
    descriptor->screens = language_screens;
    descriptor->screen_count = RV_COUNT(language_screens);
    descriptor->entries = language_entries;
    descriptor->entry_count = RV_COUNT(language_entries);
}

int rightflow_hebrew_enabled(rv_extension_handle self)
{
    return (rv_setting_get_int(self, RIGHTFLOW_SETTING_HEBREW) & 1) != 0;
}
