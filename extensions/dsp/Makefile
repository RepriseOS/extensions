# SPDX-License-Identifier: GPL-3.0-only
EXTRA_CFLAGS := -I. -DDSP_ARM_CASCADE
main_SOURCES := main.c math.c filter.c effect.c
# ARM926 long multiplies and multiply-accumulates in the sample loops.
main_ARM_SOURCES := cascade.c cascade_arm.S limiter.c
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk

# These call nothing outside the module, so a plain bl reaches every callee.
$(OUT)/main/math.c.o $(OUT)/main/filter.c.o: CFLAGS += -mno-long-calls
$(OUT)/main-arm/cascade.c.o $(OUT)/main-arm/limiter.c.o: ARM_CFLAGS += -mno-long-calls
$(OUT)/main/math.c.o $(OUT)/main/filter.c.o $(OUT)/main-arm/cascade.c.o $(OUT)/main-arm/limiter.c.o: Makefile
