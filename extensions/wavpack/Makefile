# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c wv.c \
    libwavpack/bits.c libwavpack/float.c libwavpack/metadata.c libwavpack/unpack.c
# The decorrelation passes in ARM assembly; words.c, the entropy decoder, runs per sample and is
# the decoder's hottest C, so it builds as ARM.
main_ARM_SOURCES := libwavpack/arm.S libwavpack/arml.S libwavpack/words.c
# Each function in its own section, so --gc-sections drops what the decoder
# does not call (libwavpack keeps its encoder halves in the same files).
# RV_LIBC_ARM: the decoder copies each block out of the cache.
EXTRA_CFLAGS := -DRV_LIBC_ARM -Iinclude -Ilibwavpack -DCODEC -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
# libwavpack as Rockbox ships it, warnings included.
$(OUT)/main/libwavpack/%.o: CFLAGS += -w
# words.c at -O2: profiled faster than -Os on the entropy loop.
$(OUT)/main-arm/libwavpack/%.o: ARM_CFLAGS += -w -O2
