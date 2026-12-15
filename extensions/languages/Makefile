# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c languages.c runtime_glyphs.c
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

# The Apple strings of every language, checked for form; with INPUTS naming
# osos.bin or its folder, against Apple's English too.
build/apple.bin: $(wildcard apple/*.toml) $(SDK)/apple_strings.py
	mkdir -p build
	$(PYTHON) $(SDK)/apple_strings.py pack $(if $(INPUTS),--inputs $(INPUTS)) -o $@ $(wildcard apple/*.toml)
