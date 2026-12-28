/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "rv_api.h"
#include "rv_sites.h"
#include "rv_ui.h"

/* One fix: the hooks it binds, all of them or none. begin, when set, runs
 * before the first one binds and end after the last, with 1 when all did. */
struct fix {
    const struct rv_hook *hooks;
    uint32_t count;
    void (*begin)(void);
    void (*end)(int bound);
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
extern const struct fix heap_index;
extern const struct fix gl_tiles;
extern const struct fix cover_tiles;
extern const struct fix gl_texture_loops;
extern const struct fix gl_generated_loops;
extern const struct fix cover_redraw;
extern const struct fix cover_edges;
extern const struct fix cover_arrival;
extern const struct fix array_get;
extern const struct fix font_lookup;
extern const struct fix fill_rows;
extern const struct fix extent_map;
extern const struct fix sort_compare;
extern const struct fix voice_mix;
extern const struct fix music_fade;
extern const struct fix scrub_knob;
extern const struct fix copy_rows;
extern const struct fix event_tables;
extern const struct fix cover_paths;

/* Notes the UI task. Call it there before text_width binds. */
void text_width_start(void);

/* Copies whole 32-bit pixels. The ranges do not overlap. */
void copy_words(uint32_t *to, const uint32_t *from, uint32_t words);
