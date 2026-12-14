# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c script_table.c glyph_pack.c font_glyphs.c bidi.c bidi_vendor.c
.DEFAULT_GOAL := all
ASSETS := build/glyphs-hebr.pack

build/glyphs-hebr.pack: glyphs/hebr.inc glyphs/hebr-bold.inc tools/pack_glyphs.py
	$(PYTHON) tools/pack_glyphs.py glyphs/hebr.inc glyphs/hebr-bold.inc $@

EXTRA_CFLAGS += -Ivendor/SheenBidi/Headers -Icompat -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to the RepriseOS RVX SDK))/rv.mk
