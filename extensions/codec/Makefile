# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c startup.c stream.c block.c sm1.c rate.c
# RV_LIBC_ARM: the halver copies every input sample through memcpy, and decode
# packs decoded planes into SM1 packets.
EXTRA_CFLAGS := -DRV_LIBC_ARM
main_ARM_SOURCES := halve.c decode.c
X17 ?= x17
OUT ?= build
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/pcm24.x17i: sm1/pcm24.sm sm1/dither.sm | $(OUT)
	$(X17) image $< -o $@

# Under build/ whatever OUT is, where manifest.toml names it.
build/pcm24.bin: $(OUT)/pcm24.x17i sm1/image.py
	mkdir -p build
	$(PYTHON) sm1/image.py $< $@.new && mv $@.new $@

# The half-band filter's 16 taps unroll at -O3.
$(OUT)/main-arm/halve.c.o: ARM_CFLAGS += -O3
$(OUT)/main-arm/decode.c.o: ARM_CFLAGS += -O3 -fno-section-anchors
$(OUT)/main-arm/decode.c.o: Makefile
