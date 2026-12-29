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
extern const struct fix list_slide;
extern const struct fix dirty_parts;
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
extern const struct fix cover_arrival;
extern const struct fix cover_motion;
extern const struct fix array_get;
extern const struct fix font_lookup;
extern const struct fix fill_rows;
extern const struct fix extent_map;
extern const struct fix sort_compare;
extern const struct fix voice_mix;
extern const struct fix music_fade;
extern const struct fix scrub_knob;
extern const struct fix title_clock;
extern const struct fix accessory_wait;
extern const struct fix clock_format;
extern const struct fix copy_rows;
extern const struct fix event_tables;
extern const struct fix cover_paths;
extern const struct fix menu_cover;
extern const struct fix about_pages;
extern const struct fix memo_delete;

/* Notes the UI task. Call it there before text_width binds. */
void text_width_start(void);

/* Call it before memo_delete binds. */
void memo_delete_start(rv_extension_handle handle);

/* Adds a rect (top, left, bottom, right) that was written into a window's draw
 * bitmap to the part the next swap copies. */
void frame_copy_changed(const uint8_t *bitmap, const int32_t rect[4]);

/* The area of an opaque list that hides everything below it in the root
 * window. */
int list_shield(const uint8_t *window, int32_t area[4]);

/* The view is a container of Apple's. View_child_items holds its children. */
int has_children(const uint8_t *view);

/* The view is that list or one of the views around it. */
int holds_list(const uint8_t *view);

/* The area of the last list that slid in and was opaque, or NULL. */
const int32_t *list_area(void);

/* Notes a rect drawn into a window's draw bitmap by something other than its
 * views. */
void list_overdrawn(const uint8_t *bitmap, const int32_t rect[4]);

/* Notes a rect (top, left, bottom, right) invalidated in the root window. */
void dirty_parts_add(const uint8_t *window, const int32_t rect[4]);

/* Call it once the window's dirty rect holds that rect. The UI task may have
 * drawn between the two calls when another task runs them. */
void dirty_parts_added(const uint8_t *window);

/* Copies whole 32-bit pixels. The ranges do not overlap. */
void copy_words(uint32_t *to, const uint32_t *from, uint32_t words);
