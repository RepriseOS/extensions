# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c emoji.c list_preload.c script_table.c rtl.c bidi_link.c wrapped.c
bidi_SOURCES := bidi_module.c outlines.c font_glyphs.c bidi.c bidi_vendor.c rtl.c script_table.c
EXTRA_CFLAGS += -Ivendor/SheenBidi/Headers -Icompat -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to the RepriseOS RVX SDK))/rv.mk
