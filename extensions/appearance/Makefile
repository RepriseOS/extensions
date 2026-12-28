# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c look.c parts.c choices.c style.c stock_color.c menu_covers.c \
    flat_cover.c latch.c theme_file.c theme_picker.c dark_mode.c font_setting.c \
    font_change.c page.c crc.c \
    ../shared/schedule.c ../shared/sun.c
switch_SOURCES := switch.c switch_catalog.c accent_art.c pack.c stock.c font_switch.c
switch_ARM_SOURCES := derive.c crc.c lz.c
themed_SOURCES := themed_module.c colors.c color_mix.c stock_color.c render.c catalog.c bmap.c \
    crc.c tint.c selection_bar.c cover_background.c theme.c theme_file.c assets.c
corners_SOURCES := corners_module.c
corners_ARM_SOURCES := cover_corners.c cover_lines.c
rows_SOURCES := rows_module.c list_rows.c playback_bar.c bmap.c
rows_ARM_SOURCES := picture_row.c glass_selection.c
glass_SOURCES := glass_module.c glass_views.c glass_lists.c color_mix.c
glass_ARM_SOURCES := glass.c glass_loops.S
layout_SOURCES := layout_module.c menu_layout.c
fonts_SOURCES := fonts_module.c fonts.c font_source.c font_place.c crc.c
folder_SOURCES := folder_module.c font_folder.c font_place.c crc.c
OUT ?= build
# The theme compiler and the Classic theme live in themes/ at the repository
# root: rvt.h and the bitmap catalog come from there, and Classic's colours and
# dark artwork are compiled from there into build/classic.rvt, which stays under
# build/ whatever OUT is, where manifest.toml names it.
THEMES ?= ../../themes
RVT_DATA := $(THEMES)/rvt/data
CATALOG := $(RVT_DATA)/osos-2.0.5.json
CLASSIC := build/classic.rvt
EXTRA_CFLAGS := -I$(OUT) -I../shared -I$(RVT_DATA)
include $(SDK)/rv.mk

$(OUT)/catalog.inc: $(CATALOG) tools/catalog_inc.py | $(OUT)
	$(PYTHON) tools/catalog_inc.py $< $@
$(OUT)/themed/catalog.c.o $(OUT)/rows/playback_bar.c.o $(OUT)/switch/switch_catalog.c.o: $(OUT)/catalog.inc
$(OUT)/glass_defaults.inc: tools/glass_inc.py $(THEMES)/rvt/glass.py $(RVT_DATA)/rvt.h | $(OUT)
	$(PYTHON) tools/glass_inc.py $@
$(OUT)/glass/glass_views.c.o: $(OUT)/glass_defaults.inc
$(OUT)/switch-arm/%.o: ARM_CFLAGS += -O2
$(OUT)/corners-arm/%.o: ARM_CFLAGS += -O2

# Classic's credits.toml and the licence and notice files it names.
CLASSIC_CREDITS := $(THEMES)/themes/classic/credits.toml
CLASSIC_CREDIT_FILES := $(addprefix $(THEMES)/themes/classic/,$(shell sed -nE \
    's/^[[:space:]]*(license|notice)_file[[:space:]]*=[[:space:]]*"([^"]*)".*/\2/p' $(CLASSIC_CREDITS) 2>/dev/null))
$(CLASSIC): $(THEMES)/themes/classic/theme.toml $(CLASSIC_CREDITS) $(CLASSIC_CREDIT_FILES) \
    $(wildcard $(THEMES)/rvt/licences/*) \
    $(wildcard $(THEMES)/themes/classic/dark/apple/*) $(wildcard $(THEMES)/rvt/*.py) \
    $(wildcard $(RVT_DATA)/*) tools/catalog_inc.py
	mkdir -p build
	cd $(THEMES) && $(PYTHON) -m rvt compile themes/classic --allow-reserved --strict \
	    --out $(abspath build)/classic-build >/dev/null
	$(PYTHON) tools/catalog_inc.py $(CATALOG) --check build/classic-build/classic/classic.rvt
	cp build/classic-build/classic/classic.rvt $@
