# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c
main_ARM_SOURCES := wav.c
EXTRA_CFLAGS := -DRV_LIBC_ARM
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

$(OUT)/main-arm/wav.c.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/wav.c.o: Makefile
