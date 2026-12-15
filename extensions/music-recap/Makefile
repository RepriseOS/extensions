# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c scan.c recap.c reader.c
main_ARM_SOURCES := lights.c
include $(SDK)/rv.mk

$(OUT)/main-arm/lights.c.o: ARM_CFLAGS += -O3
