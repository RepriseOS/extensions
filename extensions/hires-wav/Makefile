# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c ../shared/codec_module.c
# The decoder module loads with the first file that plays, on a hard disk at boot.
decoder_SOURCES := decoder.c
decoder_ARM_SOURCES := wav.c
EXTRA_CFLAGS := -I../shared -DCODEC_MODULE_STAY -ffunction-sections
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/decoder-arm/wav.c.o: ARM_CFLAGS += -O2
$(OUT)/decoder-arm/wav.c.o: Makefile
