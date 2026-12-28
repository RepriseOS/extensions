# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c ../shared/codec_module.c
# The decoder module loads with the first file that plays, on a hard disk at boot.
decoder_SOURCES := decoder.c
decoder_ARM_SOURCES := wav.c
# RV_LIBC_ARM: 16-bit samples are copied out of the cache.
EXTRA_CFLAGS := -I../shared -DRV_LIBC_ARM -DCODEC_MODULE_STAY -ffunction-sections
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/decoder-arm/wav.c.o: ARM_CFLAGS += -O2
$(OUT)/decoder-arm/wav.c.o: Makefile
