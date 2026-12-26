# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c emoji.c list_preload.c script_table.c outlines.c font_glyphs.c bidi.c bidi_vendor.c
EXTRA_CFLAGS += -Ivendor/SheenBidi/Headers -Icompat -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to the RepriseOS RVX SDK))/rv.mk
