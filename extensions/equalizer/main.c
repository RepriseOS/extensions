/* SPDX-License-Identifier: GPL-3.0-only */

/* Equalizer: Apple's EQ presets through a cascade with headroom, and a Custom
 * preset of five bands shaped in the editor screen.
 *
 * The count patches and the band defaults are adapted from
 * the core's payload/patches/patches.c and payload/custom_eq.ui (8fc840d)
 * by lgreitis. */

#include "engine.h"
#include "presets.h"
#include "osos-2.0.5.h"
#include "reprise.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"

static rv_extension_handle self;

/* The Custom preset that plays. */
static uint8_t values[EQ_VALUES];

/* A low shelf at 60 Hz, a peak at 1 kHz and a high shelf at 8 kHz, all flat;
 * two bands off at 250 Hz and 4 kHz. */
static const uint8_t defaults[EQ_VALUES] = {
    EQ_PRECUT_AUTO,
    EQ_LOW_SHELF,
    5,
    4,
    24,
    EQ_PEAKING,
    18,
    4,
    24,
    EQ_HIGH_SHELF,
    27,
    4,
    24,
    EQ_OFF,
    12,
    4,
    24,
    EQ_OFF,
    24,
    4,
    24,
};

static int valid(const uint8_t *v)
{
    if (v[EQ_PRECUT] >= eq_choices[EQ_PRECUT])
        return 0;
    for (unsigned int band = 0; band < EQ_BANDS; band++)
        for (unsigned int parameter = EQ_TYPE; parameter < EQ_PARAMETERS; parameter++)
            if (v[eq_slot(band, parameter)] >= eq_choices[parameter])
                return 0;
    return 1;
}

/* Plays what the store holds, the defaults when it holds nothing usable. */
static void load(void)
{
    uint8_t stored[EQ_VALUES];
    const uint8_t *wanted = defaults;
    if (rv_setting_read(self, KEY_VALUES, stored, sizeof stored) == sizeof stored &&
        valid(stored))
        wanted = stored;
    if (!memcmp(values, wanted, EQ_VALUES))
        return;
    memcpy(values, wanted, EQ_VALUES);
    if (!eq_publish(values)) {
        memcpy(values, defaults, EQ_VALUES);
        eq_publish(values);
    }
}

static void set(const uint8_t *choices)
{
    if (eq_publish(choices))
        memcpy(values, choices, EQ_VALUES);
}

static void change(unsigned int slot, unsigned int choice)
{
    uint8_t trial[EQ_VALUES];
    memcpy(trial, values, EQ_VALUES);
    trial[slot] = (uint8_t)choice;
    set(trial);
}

static void save(void)
{
    rv_setting_write(self, KEY_VALUES, RV_SETTING_TYPE_BLOB, values, EQ_VALUES);
}

static const struct eq_link link = {values, defaults, change,
                                    set,    save,     eq_custom_response};

/* The Custom EQ record of the earlier core: the EQ_VALUES choices as words in
 * the slot order of shared.h, then a layout word from the Auto precut on. */
enum { LEGACY_KEY = 0x20514543 /* "CEQ " */, LEGACY_LAYOUT_AUTO_PRECUT = 1 };

/* Only the first start imports the old core's Custom EQ record. Whatever it
 * holds, KEY_VALUES is written, so a later boot cannot import it; on a core
 * without the reprise library nothing is imported. The row flag takes its
 * first value from Apple's EQ preference: Custom was the preset selected
 * when that is the row after Apple's last. */
static void import_legacy(void)
{
    uint8_t stored[EQ_VALUES];
    if (reprise_legacy_preference &&
        rv_setting_read(self, KEY_VALUES, stored, sizeof stored) != sizeof stored) {
        uint32_t record[EQ_VALUES + 1];
        uint32_t bytes = (reprise_legacy_preference)(LEGACY_KEY, record, sizeof record);
        int usable = bytes == sizeof record || bytes == sizeof record - 4;
        /* Auto took precut choice 0; earlier layouts start at 0 dB. */
        if (usable &&
            (bytes < sizeof record || record[EQ_VALUES] < LEGACY_LAYOUT_AUTO_PRECUT)) {
            usable = record[EQ_PRECUT] < eq_choices[EQ_PRECUT] - 1u;
            record[EQ_PRECUT]++;
        }
        for (unsigned int i = 0; usable && i < EQ_VALUES; i++) {
            usable = record[i] <= 0xff;
            stored[i] = (uint8_t)record[i];
        }
        rv_setting_write(self, KEY_VALUES, RV_SETTING_TYPE_BLOB,
                           usable && valid(stored) ? stored : defaults, EQ_VALUES);
    }
    int32_t shown;
    void *preferences = PreferencesService_Get();
    if (preferences && rv_setting_read(self, KEY_CUSTOM_SHOWN, &shown,
                                         sizeof shown) != sizeof shown) {
        typedef uint32_t (*get_fn)(void *, uint32_t, uint32_t);
        shown = RV_METHOD(preferences, Preferences_get_method,
                          get_fn)(preferences, Preference_EQMenuIndex,
                                  Service_Preferences) == EQ_PresetCount;
        rv_setting_write(self, KEY_CUSTOM_SHOWN, RV_SETTING_TYPE_BOOL, &shown,
                           sizeof shown);
    }
}

static void open_editor(const struct rv_context *ctx)
{
    (void)ctx;
    rv_ui_push(self, "editor", (void *)&link);
}

/* The Settings row shows while Custom plays. The stored flag carries over a
 * boot: MediaPlayer_GetInstance builds the player on first use, too early while
 * extensions load, and the preset it then takes is the one stored anyway. */
static uint32_t eq_apply(uintptr_t player, uint32_t settings_id, const void *next)
{
    uint32_t result = rv_hook_next(next, player, settings_id, 0, 0, 0, 0);
    int custom = MediaPlayer_GetEQSettingsId((void *)player) == EQ_CUSTOM_SETTINGS_ID;
    if (rv_setting_get_int(self, KEY_CUSTOM_SHOWN) != custom)
        rv_setting_set_int(self, KEY_CUSTOM_SHOWN, custom);
    return result;
}

static void setting_changed(uint16_t key)
{
    if (key == KEY_VALUES || key == RV_SETTING_KEY_ALL)
        load();
}

static void unload(void)
{
    /* Apple's code has no row for Custom once the tables are its own again. */
    if (MediaPlayer_GetEQSettingsId(MediaPlayer_GetInstance()) == EQ_CUSTOM_SETTINGS_ID)
        SettingsModel_SelectEQMenuIndex(SettingsModel_GetInstance(), 0);
    eq_engine_stop();
}

/* Bound in this order: the engine before anything can ask for the Custom
 * preset, the tables before the counts that reach into them, the id map last. */
static uint32_t on_output(uint32_t samples, uint32_t frames, uint32_t context,
                          const void *next)
{
    eq_output_frames(frames);
    return rv_hook_next(next, samples, frames, context, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_AudioOutputQueue_Get_call, on_output),
    RV_HOOK_REPLACE(RV_SITE_EQ_Process_slot, eq_process),
    RV_HOOK_REPLACE(RV_SITE_EQ_Reset_slot, eq_reset),
    RV_HOOK_REPLACE(RV_SITE_EQ_SetPreset_Load_call, eq_load),
    RV_HOOK_REPLACE(RV_SITE_EQ_SetRate_Load_call, eq_load),
    RV_HOOK_WORD(RV_SITE_EQ_DspCount_word, 0xe3510018), /* cmp r1, #EQ_ROWS */
    RV_HOOK_POINTER(RV_SITE_EQ_MenuIds_literal, eq_preset_ids),
    RV_HOOK_POINTER(RV_SITE_EQ_SettingsIds_literal, eq_preset_ids),
    RV_HOOK_POINTER(RV_SITE_EQ_PreviewTable_literal, eq_preset_rows),
    RV_HOOK_POINTER(RV_SITE_EQ_NameTable_literal, eq_preset_rows),
    RV_HOOK_POINTER(RV_SITE_EQ_ResourceTable_literal, eq_preset_rows),
    RV_HOOK_WORD(RV_SITE_EQ_PreviewCount_word, 0xe3510018),  /* cmp r1, #EQ_ROWS */
    RV_HOOK_WORD(RV_SITE_EQ_NameCount_word, 0xe3510018),     /* cmp r1, #EQ_ROWS */
    RV_HOOK_WORD(RV_SITE_EQ_SettingsCount_word, 0xe3520018), /* cmp r2, #EQ_ROWS */
    RV_HOOK_WORD(RV_SITE_EQ_ProviderCount_word, 0xe3a00018), /* mov r0, #EQ_ROWS */
    RV_HOOK_WORD(RV_SITE_EQ_ResourceCount_word, 0xe3550018), /* cmp r5, #EQ_ROWS */
    RV_HOOK_REPLACE(RV_SITE_EQ_TrackPreset_call, eq_track_preset),
    RV_HOOK_REPLACE(RV_SITE_EQ_SettingsIdToDspPreset_entry, eq_map_preset),
    RV_HOOK_FILTER(RV_SITE_EQ_ApplySettingsId_slot, eq_apply),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_CUSTOM_SHOWN, 0, 0),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_EQ,
                  RV_ROW_ACTION(RV_TEXT(edit_eq), open_editor),
                  .pane = RV_PANE(.caption = RV_TEXT(adjust_your_sound),
                                  .bitmap = RV_BITMAP("settings-eq")),
                  .shown_by = KEY_CUSTOM_SHOWN, .host = "sound-menu",
                  .host_screen = "sound", .host_after = "eq"),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    .unload = unload,
    .setting_changed = setting_changed,
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    uint32_t name = rv_resource_text(self, RV_TEXT_STOCK(custom));
    if (!name)
        return NULL;
    eq_presets_start(name);
    import_legacy();
    load();
    return &extension;
}
