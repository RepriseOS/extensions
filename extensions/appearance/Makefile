# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c look.c choices.c style.c render.c catalog.c crc.c tint.c selection_bar.c \
    menu_covers.c menu_layout.c list_rows.c playback_bar.c glass_views.c glass_lists.c \
    flat_cover.c \
    cover_background.c latch.c theme.c theme_picker.c assets.c dark_mode.c fonts.c \
    font_source.c font_folder.c \
    ../shared/schedule.c ../shared/sun.c
main_ARM_SOURCES := picture_row.c cover_corners.c cover_lines.c glass.c glass_loops.S
switch_SOURCES := switch.c switch_catalog.c accent_art.c pack.c stock.c font_switch.c
switch_ARM_SOURCES := derive.c crc.c lz.c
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
$(OUT)/main/catalog.c.o $(OUT)/switch/switch_catalog.c.o: $(OUT)/catalog.inc
$(OUT)/glass_defaults.inc: tools/glass_inc.py $(THEMES)/rvt/glass.py $(RVT_DATA)/rvt.h | $(OUT)
	$(PYTHON) tools/glass_inc.py $@
$(OUT)/main/glass_views.c.o: $(OUT)/glass_defaults.inc
$(OUT)/switch-arm/%.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/cover_corners.c.o $(OUT)/main-arm/cover_lines.c.o: ARM_CFLAGS += -O2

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
