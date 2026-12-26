# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c
recap_SOURCES := screen.c scan.c recap.c reader.c
recap_ARM_SOURCES := lights.c
include $(SDK)/rv.mk

$(OUT)/recap-arm/lights.c.o: ARM_CFLAGS += -O3
