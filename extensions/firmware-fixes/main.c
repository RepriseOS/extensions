/* SPDX-License-Identifier: GPL-3.0-only */

/* Fixes to Apple's firmware, one file each in fixes/. Each fix binds on its
 * own: a fix whose sites this core lacks stays off, and the others bind. */

#include "fix.h"
#include "../shared/cover_flow_memory.h"
#include "fixes/cover_tiles.h"
#include "fixes/gl_texture_loops.h"

static const struct fix *const fixes[] = {
    &long_audio,
    &fast_seek,
    &now_playing_events,
    &idle_clock_backlight,
    &artwork_reflection,
    &list_slide,
    &dirty_parts,
    &frame_copy,
    &frame_clean,
    &bitmap_blits,
    &text_width,
    &heap_index,
    &gl_tiles,
    &cover_tiles,
    &gl_texture_loops,
    &gl_generated_loops,
    &cover_redraw,
    &cover_arrival,
    &cover_motion,
    &array_get,
    &font_lookup,
    &fill_rows,
    &extent_map,
    &sort_compare,
    &voice_mix,
    &music_fade,
    &scrub_knob,
    &title_clock,
    &accessory_wait,
    &clock_format,
    &copy_rows,
    &event_tables,
    &cover_paths,
    &menu_cover,
    &about_pages,
    &memo_delete,
    NULL,
};

static int bind_all(rv_extension_handle self, const struct fix *fix)
{
    for (uint32_t i = 0; i < fix->count; i++) {
        if (rv_hook_bind(self, &fix->hooks[i]) != RV_OK) {
            while (i--)
                rv_hook_unbind(self, &fix->hooks[i]);
            return 0;
        }
    }
    return 1;
}

static void bind(rv_extension_handle self, const struct fix *fix)
{
    if (fix->begin)
        fix->begin();
    int bound = bind_all(self, fix);
    if (fix->end)
        fix->end(bound);
}

static void soften(int down)
{
    gl_soft_textures = down;
}

static const struct cover_ground_service cover_ground = {COVER_GROUND_ID,
                                                         cover_tiles_paint_with,
                                                         cover_tiles_has_depths,
                                                         cover_tiles_depth,
                                                         cover_tiles_set_depth,
                                                         cover_tiles_compare,
                                                         soften};

RV_DESCRIPTOR(extension, .service = &cover_ground);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    text_width_start();
    memo_delete_start(handle);
    for (const struct fix *const *fix = fixes; *fix; fix++)
        bind(handle, *fix);
    cover_flow_memory_start(handle, COVER_TILES_MEMORY, cover_tiles_set_memory);
    return &extension;
}
