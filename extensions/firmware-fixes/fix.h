/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "rv_api.h"
#include "rv_sites.h"
#include "rv_ui.h"

/* One fix: the hooks it binds, all of them or none. */
struct fix {
    const struct rv_hook *hooks;
    uint32_t count;
};

#define FIX(hooks_) {.hooks = (hooks_), .count = sizeof(hooks_) / sizeof((hooks_)[0])}

extern const struct fix long_audio;
extern const struct fix fast_seek;
extern const struct fix now_playing_events;
extern const struct fix idle_clock_backlight;
extern const struct fix artwork_reflection;
extern const struct fix menu_slide;
extern const struct fix frame_copy;
extern const struct fix frame_clean;
extern const struct fix bitmap_blits;
extern const struct fix text_width;

/* Notes the UI task. Call it there before text_width binds. */
void text_width_start(void);
