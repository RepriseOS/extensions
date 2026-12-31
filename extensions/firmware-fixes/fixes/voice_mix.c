/* SPDX-License-Identifier: GPL-3.0-only */

/* The game mixer picks a function for each sound from a table, by the sound's
 * format. The four for sounds with a rate of their own go to voice_mix.S. */

#include "../fix.h"
#include "osos-2.0.5.h"

typedef void voice_mixer(void *voice, int16_t *out, const int16_t *mix,
                         const void *samples, uint32_t *frames);
voice_mixer voice_mix_mono16, voice_mix_mono8, voice_mix_stereo16, voice_mix_stereo8;

static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_AudioVoice_MixMono16Resampled_slot, voice_mix_mono16),
    RV_HOOK_POINTER(RV_SITE_AudioVoice_MixMono8Resampled_slot, voice_mix_mono8),
    RV_HOOK_POINTER(RV_SITE_AudioVoice_MixStereo16Resampled_slot, voice_mix_stereo16),
    RV_HOOK_POINTER(RV_SITE_AudioVoice_MixStereo8Resampled_slot, voice_mix_stereo8),
};

const struct fix voice_mix = FIX(hooks);
