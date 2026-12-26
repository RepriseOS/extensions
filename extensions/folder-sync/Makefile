# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c
import_SOURCES := import.c port.c $(wildcard libsync/*.c libsync/audio/*.c artwork/*.c)
import_ARM_SOURCES := jpeg/tjpgd.c
include $(SDK)/rv.mk

$(OUT)/import-arm/jpeg/tjpgd.c.o: ARM_CFLAGS += -O2
$(OUT)/import-arm/jpeg/tjpgd.c.o: Makefile
