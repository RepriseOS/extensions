# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c ../shared/codec_module.c
# The decoder module loads with the first file that plays.
decoder_SOURCES := decoder.c oggvorbis.c ../shared/ogg/ogg.c qsort.c
# Tremor's fixed-point multiplies are ARM inline assembly (asm_arm.h), which
# Thumb cannot encode; Rockbox's MDCT shares them.
decoder_ARM_SOURCES := \
    libtremor/bitwise.c libtremor/block.c libtremor/codebook.c libtremor/floor0.c \
    libtremor/floor1.c libtremor/info.c libtremor/mapping0.c \
    libtremor/registry.c libtremor/res012.c libtremor/sharedbook.c libtremor/synthesis.c \
    libtremor/window.c \
    lib/mdct.c lib/fft-ffmpeg.c lib/mdct_lookup.c
# RV_LIBC_ARM: Tremor clears and copies its PCM buffers through memset and memcpy on every packet.
# CODEC_SIZE=0x80000: each codebook's first lookup table has 2^(ilog(used entries)+1) entries,
# clamped to 32..256 (sharedbook.c). At q10 decoding takes about 2.6 M fewer instructions per audio
# second. The tables take about 27 KB more heap.
EXTRA_CFLAGS := -I../shared -DRV_LIBC_ARM -DCODEC_SIZE=0x80000 -I../shared/ogg -Iinclude -Ilibtremor -Ilib -DROCKBOX -ffunction-sections -fdata-sections
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
# Tremor and the MDCT as Rockbox ships them, warnings included.
$(OUT)/decoder-arm/%.o: ARM_CFLAGS += -w -std=gnu11

tremor_o2 := $(addprefix $(OUT)/decoder-arm/libtremor/,codebook.c.o res012.c.o floor1.c.o) \
             $(OUT)/decoder-arm/lib/mdct.c.o
$(tremor_o2): ARM_CFLAGS += -O2
$(OUT)/decoder-arm/lib/fft-ffmpeg.c.o: ARM_CFLAGS += -O3
$(tremor_o2) $(OUT)/decoder-arm/lib/fft-ffmpeg.c.o: Makefile
