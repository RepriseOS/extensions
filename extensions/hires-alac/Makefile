# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c
# The packet table and Rockbox's ALAC decoder run on ARM; libalac/arm.S holds
# the decoder's adaptive predictor.
main_ARM_SOURCES := mp4.c libalac/alac.c libalac/arm.S
EXTRA_CFLAGS := -Iinclude -Ilibalac
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/main-arm/mp4.c.o: ARM_CFLAGS += -O2
# GNU C, as Rockbox builds it: the bit reader holds a value with an empty asm.
$(OUT)/main-arm/libalac/alac.c.o: ARM_CFLAGS += -O3 -std=gnu11
$(OUT)/main-arm/mp4.c.o $(OUT)/main-arm/libalac/alac.c.o: Makefile
