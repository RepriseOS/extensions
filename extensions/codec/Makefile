# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c startup.c stream.c block.c sm1.c rate.c
# RV_LIBC_ARM: the halver copies every input sample through memcpy, and decode
# packs decoded planes into SM1 packets.
EXTRA_CFLAGS := -DRV_LIBC_ARM
main_ARM_SOURCES := halve.c decode.c
X17 ?= x17
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/pcm24.x17i: sm1/pcm24.sm sm1/dither.sm | $(OUT)
	$(X17) image $< -o $@

$(OUT)/pcm24.inc: $(OUT)/pcm24.x17i sm1/image.py | $(OUT)
	$(PYTHON) sm1/image.py $< $@.new && mv $@.new $@

$(OUT)/main/sm1.c.o: CFLAGS += -I$(OUT)
$(OUT)/main/sm1.c.o: $(OUT)/pcm24.inc Makefile
# The half-band filter's 16 taps unroll at -O3.
$(OUT)/main-arm/halve.c.o: ARM_CFLAGS += -O3
$(OUT)/main-arm/decode.c.o: ARM_CFLAGS += -O3 -fno-section-anchors
$(OUT)/main-arm/decode.c.o: Makefile
