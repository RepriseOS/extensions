# SPDX-License-Identifier: GPL-3.0-only
# The eApp that plays PodBox Arcade carts. Homebrew's Makefile builds only the
# image and embeds it, so the package's fields below are never shown.
ID := arcade
NAME := Arcade
VERSION := 1.0
AUTHOR := RepriseOS contributors
REPOSITORY := https://github.com/RepriseOS/extensions
ICON := ../assets/apps.png
CREDITS := ../credits.toml
HEAP_KIB := 1024
engine := $(addprefix engine/games/arcade/,\
    vm.c gc.c loader.c verify.c natives.c json.c core_colour.c core_draw.c core_input.c \
    core_math.c core_sound.c sys_actors.c sys_cells.c sys_data.c sys_grid.c sys_land.c \
    sys_links.c sys_noise.c sys_opt.c sys_path.c sys_plane.c sys_score.c sys_speak.c sys_ui.c \
    sys_walls.c present.c music_bar.c music_mood.c \
    music_clock.c cells_arm.S draw_arm.S links_arm.S present_arm.S) \
    $(addprefix engine/audio/,beat_hops.c beat_track.c beat_analyse.c spectrum_meter.c) \
    engine/fixedpoint/fixedpoint.c
SOURCES := shell.c menus.c store.c music.c beat.c colours.c window.c resume.c text.c font.c player.c string.c switch.S \
    ../../shared/cover_color.c $(engine)
# ROCKBOX turns the engine's ARM assembly on.
EXTRA_CFLAGS := -O2 -std=gnu11 -DROCKBOX -Ilibc -Iplayer -Iengine -Iengine/fixedpoint
# resume.c compares the build id.
EXTRA_LDFLAGS := -Wl,--build-id=md5
include $(SDK)/eapp.mk

# The menus' words; English first.
PYTHON ?= python3
words := text/en.toml $(filter-out text/en.toml,$(sort $(wildcard text/*.toml)))
font := engine/games/arcade/core_textfont.h
$(OUT)/words.h: text/table.py $(font) $(words)
	@mkdir -p $(@D)
	$(PYTHON) text/table.py $(font) $@ $(words)
$(EAPP_OBJECTS): $(OUT)/words.h
