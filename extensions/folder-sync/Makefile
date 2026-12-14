# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c port.c libsync.c covers.c
main_ARM_SOURCES := jpeg/tjpgd.c
include $(SDK)/rv.mk

$(OUT)/main-arm/jpeg/tjpgd.c.o: ARM_CFLAGS += -O2
$(OUT)/main-arm/jpeg/tjpgd.c.o: Makefile
