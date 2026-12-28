/* SPDX-License-Identifier: GPL-3.0-only */

/* Compressor: Settings > Compressor opens the editor screen, which switches
 * the compressor on and shapes its six values. The output-stage hook runs what
 * is chosen on every buffer. */

#include "rv_api.h"
#include "rv_audio.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "shared.h"

static rv_extension_handle self;

static const struct rv_setting settings[] = {
    RV_SETTING_INT(KEY_ON, RV_TEXT(compressor), ON_DEFAULT, 0, ON_LABELS - 1),
    RV_SETTING_INT(KEY_THRESHOLD, 0, THRESHOLD_DEFAULT, 0, THRESHOLD_LABELS - 1),
    RV_SETTING_INT(KEY_MAKEUP, 0, MAKEUP_DEFAULT, 0, MAKEUP_LABELS - 1),
    RV_SETTING_INT(KEY_RATIO, 0, RATIO_DEFAULT, 0, RATIO_LABELS - 1),
    RV_SETTING_INT(KEY_KNEE, 0, KNEE_DEFAULT, 0, KNEE_LABELS - 1),
    RV_SETTING_INT(KEY_ATTACK, 0, ATTACK_DEFAULT, 0, ATTACK_LABELS - 1),
    RV_SETTING_INT(KEY_RELEASE, 0, RELEASE_DEFAULT, 0, RELEASE_LABELS - 1),
};

/* Leaves what the settings say for the pump task. */
static void publish(void)
{
    struct compressor_set set = {
        .on = (uint8_t)rv_setting_get_int(self, KEY_ON),
        .threshold_db = (int8_t)threshold_db(rv_setting_get_int(self, KEY_THRESHOLD)),
        .makeup = (uint8_t)rv_setting_get_int(self, KEY_MAKEUP),
        .ratio = (uint8_t)rv_setting_get_int(self, KEY_RATIO),
        .knee = (uint8_t)rv_setting_get_int(self, KEY_KNEE),
        .attack_ms = (uint16_t)attack_ms(rv_setting_get_int(self, KEY_ATTACK)),
        .release_ms = (uint16_t)release_ms(rv_setting_get_int(self, KEY_RELEASE)),
    };
    compressor_publish(&set);
}

static void setting_changed(uint16_t key)
{
    (void)key;
    publish();
}

/* The processed output before Apple submits it: (samples, frames, context).
 * Only 16-bit stereo at the rates the delay line is sized for is touched. */
static uint32_t on_output(uint32_t samples, uint32_t frames, uint32_t context,
                          const void *next)
{
    uint32_t rate;
    if (rv_audio_stereo16((const void *)context, frames, 8000, 48000, &rate))
        dsp_effect_process(&compressor_slot, (int16_t *)samples, frames, rate);
    return rv_hook_next(next, samples, frames, context, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_AudioOutputQueue_Get_call, on_output,
                      RV_AUDIO_STAGE_COMPRESSOR),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_SOUND_CHECK,
                  RV_ROW_PUSH(RV_TEXT(compressor), "editor"),
                  .pane = RV_PANE(.bitmap = RV_BITMAP("settings-compressor"),
                                  .caption_setting = KEY_ON),
                  .host = "sound-menu", .host_screen = "sound",
                  .host_after = "sound-check"),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    .setting_changed = setting_changed,
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    compressor_slot.self = handle;
    compressor_slot.publish = publish;
    return &extension;
}
