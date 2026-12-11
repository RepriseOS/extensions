# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c
# <= 48 kHz <= 16-bit FLAC decodes on SM1; wider/higher-rate streams use libffmpegFLAC ARM.
main_ARM_SOURCES := libffmpegFLAC/arm.S crc16.c flac.c sm1_packet.c libffmpegFLAC/decoder.c
EXTRA_CFLAGS := -Iinclude -IlibffmpegFLAC
X17 ?= x17
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/crc16-table.h: crc16-table.py | $(OUT)
	$(PYTHON) $< > $@.new && mv $@.new $@

$(OUT)/flac.x17i: sm1/flac.sm sm1/reader.sm sm1/output.sm ../codec/sm1/dither.sm | $(OUT)
	$(X17) image $< -o $@

$(OUT)/flac.inc: $(OUT)/flac.x17i ../codec/sm1/image.py | $(OUT)
	$(PYTHON) ../codec/sm1/image.py $< $@.new && mv $@.new $@

$(OUT)/main-arm/crc16.c.o: ARM_CFLAGS += -I$(OUT) -O2
$(OUT)/main-arm/crc16.c.o: $(OUT)/crc16-table.h Makefile

$(OUT)/main-arm/sm1_packet.c.o: ARM_CFLAGS += -I$(OUT) -O2
$(OUT)/main-arm/sm1_packet.c.o: $(OUT)/flac.inc Makefile

$(OUT)/main-arm/flac.c.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/libffmpegFLAC/decoder.c.o: ARM_CFLAGS += -O3
$(OUT)/main-arm/flac.c.o $(OUT)/main-arm/libffmpegFLAC/decoder.c.o: Makefile
