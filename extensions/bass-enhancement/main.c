/* SPDX-License-Identifier: GPL-3.0-only */

/* Bass Enhancement: Settings > Bass Enhancement opens the editor screen, which
 * holds the strength, Off or 25 to 100 %. The output-stage hook runs what is
 * chosen on every buffer. */

#include "rv_api.h"
#include "bank.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "shared.h"

static rv_extension_handle self;
static struct dsp_effect_slot slot = {.type = &bank_effect};
_Static_assert(BANK_STAGES == BASS_STAGES, "the Makefile's BANK_STAGES");

static const char *label_text(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return strength_label(self, value);
}

static const struct rv_setting settings[] = {
    RV_SETTING_LABELLED(KEY_STRENGTH, RV_TEXT(bass_enhancement), STRENGTH_DEFAULT,
                        strength_labels, .label_text = label_text,
                        .caption_text = label_text),
};

/* Designs the filters of the chosen strength, none for Off, and leaves them for
 * the pump task. */
static void publish(void)
{
    unsigned int strength = (unsigned int)rv_setting_get_int(self, KEY_STRENGTH);
    struct bank_set set = {.on = strength != BASS_OFF};
    for (unsigned int b = 0; set.on && b < BANKS; b++) {
        unsigned int precut;
        if (!bass_design(set.coefficients[b], &precut, strength, bank_rate(b)))
            set.on = 0;
    }
    bank_publish(&slot, &set);
}

static void setting_changed(uint16_t key)
{
    (void)key;
    publish();
}

/* The processed output before Apple submits it: (samples, frames, context).
 * Only 16-bit stereo is touched. */
static uint32_t on_output(uint32_t samples, uint32_t frames, uint32_t context,
                          const void *next)
{
    uint32_t rate;
    if (rv_audio_stereo16((const void *)context, frames, 0, UINT32_MAX, &rate))
        dsp_effect_process(&slot, (int16_t *)samples, frames, rate);
    return rv_hook_next(next, samples, frames, context, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_AudioOutputQueue_Get_call, on_output,
                      RV_AUDIO_STAGE_BASS_ENHANCEMENT),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_SOUND_CHECK,
                  RV_ROW_PUSH(RV_TEXT(bass_enhancement), "editor"),
                  .pane = RV_PANE(.bitmap = RV_BITMAP("settings-bass-enhancement"),
                                  .caption_setting = KEY_STRENGTH),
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
    self = slot.self = handle;
    slot.publish = publish;
    return &extension;
}
