# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c fixes/long_audio.c fixes/fast_seek.c fixes/now_playing_events.c \
                fixes/idle_clock_backlight.c fixes/artwork_reflection.c \
                fixes/bitmap_blit_hooks.c fixes/text_width.c \
                fixes/gl_tiles.c fixes/gl_texture_loops.c fixes/gl_generated_loops.c \
                fixes/cover_redraw.c fixes/cover_arrival.c fixes/cover_motion.c \
                fixes/array_get.c fixes/font_lookup.c \
                fixes/extent_map.c fixes/voice_mix.c fixes/event_tables.c fixes/cover_paths.c \
                fixes/scrub_knob.c fixes/title_clock.c fixes/menu_cover.c fixes/about_pages.c \
                fixes/accessory_wait.c fixes/clock_format.c \
                ../shared/cover_flow_memory.c
main_ARM_SOURCES := fixes/music_fade.c fixes/bitmap_blits.c fixes/frame_copy.c fixes/heap_index.c \
                    fixes/gl_tile_rows.S fixes/gl_depth_test.S fixes/gl_texture_loops.S \
                    fixes/gl_lit_texture.S fixes/array_get.S \
                    fixes/fill_rows.c fixes/sort_compare.c fixes/voice_mix.S \
                    fixes/gl_blended_textures.S fixes/copy_rows.c fixes/list_slide.c fixes/dirty_parts.c \
                    fixes/cover_tiles.c fixes/cover_loops.S fixes/cover_masks.S \
                    fixes/gl_soft_texture.S fixes/menu_cover_loops.c fixes/idle_clock_time.c
include $(SDK)/rv.mk
