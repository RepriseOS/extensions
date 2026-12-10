# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c glyph_cache.c metadata_draw.c native_glyphs.c hebrew_visual.c bidi_vendor.c
.DEFAULT_GOAL := all
ASSETS := build/hebrew-glyphs.pack

.PHONY: glyph-asset
glyph-asset: build/hebrew-glyphs.pack
build/hebrew-glyphs.pack: hebrew_glyphs.inc hebrew_bold_glyphs.inc scripts/pack_glyphs.py
	$(PYTHON) scripts/pack_glyphs.py hebrew_glyphs.inc hebrew_bold_glyphs.inc $@

EXTRA_CFLAGS += -Ivendor/SheenBidi/Headers -Icompat -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to the patched RepriseOS RVX SDK))/rv.mk
