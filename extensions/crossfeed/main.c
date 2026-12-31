/* SPDX-License-Identifier: GPL-3.0-only */

/* Crossfeed: Settings > Crossfeed opens the editor screen, which holds the
 * mode, Off, Simple or Custom, and the five values of the Custom cross path.
 * The output-stage hook runs what is chosen on every buffer. */

#include "../shared/legacy.h"
#include "modes.h"
#include "rv_api.h"
#include "rv_audio.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "shared.h"

static rv_extension_handle self;

static const struct rv_setting settings[] = {
    RV_SETTING_LABELLED(KEY_MODE, RV_TEXT(crossfeed), MODE_DEFAULT, mode_labels),
    RV_SETTING_INT(KEY_DIRECT, 0, DIRECT_DEFAULT, 0, DIRECT_LABELS - 1),
    RV_SETTING_INT(KEY_CROSS, 0, CROSS_DEFAULT, 0, CROSS_LABELS - 1),
    RV_SETTING_INT(KEY_HF, 0, HF_DEFAULT, 0, HF_LABELS - 1),
    RV_SETTING_INT(KEY_CUTOFF, 0, CUTOFF_DEFAULT, 0, CUTOFF_LABELS - 1),
    RV_SETTING_INT(KEY_PRECUT, 0, PRECUT_DEFAULT, 0, PRECUT_LABELS - 1),
};

/* Leaves what the settings say for the pump task. */
static void publish(void)
{
    struct crossfeed_set set = {
        .mode = (uint8_t)rv_setting_get_int(self, KEY_MODE),
        .direct_tenths = (int16_t)direct_tenths(rv_setting_get_int(self, KEY_DIRECT)),
        .cross_tenths = (int16_t)cross_tenths(rv_setting_get_int(self, KEY_CROSS)),
        .hf_tenths = (int16_t)hf_tenths(rv_setting_get_int(self, KEY_HF)),
        .cutoff_hz = (uint16_t)cutoff_hz(rv_setting_get_int(self, KEY_CUTOFF)),
        .precut_tenths = (int16_t)precut_tenths(rv_setting_get_int(self, KEY_PRECUT)),
    };
    crossfeed_publish(&set);
}

static int first_load = 1;

static void setting_changed(uint16_t key)
{
    if (key == RV_SETTING_KEY_ALL) {
        int import = first_load;
        first_load = 0;
        migrate_switch(self, import, KEY_MODE, 0x44454658, 0x31465843,
                       CROSSFEED_SIMPLE, CROSSFEED_OFF, RV_SETTING_TYPE_INT);
    }
    publish();
}

/* The processed output before Apple submits it: (samples, frames, context).
 * Only 16-bit stereo at the rates the filters are designed for is touched. */
static uint32_t on_output(uint32_t samples, uint32_t frames, uint32_t context,
                          const void *next)
{
    uint32_t rate;
    if (rv_audio_stereo16((const void *)context, frames, 8000, 48000, &rate))
        dsp_effect_process(&crossfeed_slot, (int16_t *)samples, frames, rate);
    return rv_hook_next(next, samples, frames, context, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_AudioOutputQueue_Get_call, on_output,
                      RV_AUDIO_STAGE_CROSSFEED),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_SOUND_CHECK,
                  RV_ROW_PUSH(RV_TEXT(crossfeed), "editor"),
                  .pane = RV_PANE(.bitmap = RV_BITMAP("settings-crossfeed"),
                                  .caption_setting = KEY_MODE),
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
    crossfeed_slot.self = handle;
    crossfeed_slot.publish = publish;
    return &extension;
}
