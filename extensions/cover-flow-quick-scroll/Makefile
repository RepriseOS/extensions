# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c labels.c box.c
main_ARM_SOURCES := blend.c
include $(SDK)/rv.mk

$(OUT)/main-arm/blend.c.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/blend.c.o: Makefile
