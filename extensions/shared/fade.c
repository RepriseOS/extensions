/* SPDX-License-Identifier: GPL-3.0-only */
#include "fade.h"
#include "osos-2.0.5.h"
#include "rv_api.h"

#define WORD(field) RV_FIELD(AudioMixer_Get(), field, volatile uint32_t)
#define FLAG(field) RV_FIELD(AudioMixer_Get(), field, volatile uint8_t)

static uint8_t fading;

static void ramp(uint32_t target, uint32_t ms)
{
    /* The output task reads the request first, so it comes last. */
    WORD(AudioMixer_ramp_ms) = ms;
    WORD(AudioMixer_ramp_target) = target;
    FLAG(AudioMixer_ramp_requested) = 1;
}

void fade_silence(void)
{
    if (WORD(AudioMixer_duck_count) ||
        WORD(AudioMixer_music_level) != AudioMixer_FullMusicLevel)
        return;
    WORD(AudioMixer_music_level) = 0;
    fading = 1;
}

void fade_fall(uint32_t ms)
{
    if (WORD(AudioMixer_duck_count) ||
        WORD(AudioMixer_music_level) != AudioMixer_FullMusicLevel)
        return;
    fading = 1;
    ramp(0, ms);
}

void fade_end(void)
{
    if (!fading)
        return;
    fading = 0;
    /* A game that began meanwhile has noted a level from within the fade. */
    WORD(AudioMixer_duck_restore_level) = AudioMixer_FullMusicLevel;
    if (WORD(AudioMixer_duck_count))
        return;
    FLAG(AudioMixer_ramp_requested) = 0;
    FLAG(AudioMixer_ramping) = 0;
    WORD(AudioMixer_music_level) = AudioMixer_FullMusicLevel;
}
