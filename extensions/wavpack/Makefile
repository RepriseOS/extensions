# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c \
    libwavpack/bits.c libwavpack/float.c libwavpack/metadata.c
# The decorrelation passes in ARM assembly; words.c, the entropy decoder, runs per sample and is
# the decoder's hottest C, so it builds as ARM.
main_ARM_SOURCES := split.S libwavpack/arm.S libwavpack/arml.S libwavpack/words.c libwavpack/unpack.c wv.c
# Each function in its own section, so --gc-sections drops what the decoder
# does not call (libwavpack keeps its encoder halves in the same files).
# RV_LIBC_ARM: the decoder copies each block out of the cache.
EXTRA_CFLAGS := -DRV_LIBC_ARM -Iinclude -Ilibwavpack -DCODEC -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
# libwavpack as Rockbox ships it, warnings included.
$(OUT)/main/libwavpack/%.o: CFLAGS += -w
$(OUT)/main-arm/libwavpack/%.o: ARM_CFLAGS += -w

$(OUT)/main-arm/libwavpack/unpack.c.o $(OUT)/main-arm/wv.c.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/libwavpack/unpack.c.o $(OUT)/main-arm/wv.c.o: Makefile
$(OUT)/main-arm/libwavpack/words.c.o: ARM_CFLAGS += -O3
$(OUT)/main-arm/libwavpack/words.c.o: Makefile
