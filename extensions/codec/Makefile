# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c stream.c block.c rate.c decode.c
# RV_LIBC_ARM: the halver copies every input sample through memcpy.
EXTRA_CFLAGS := -DRV_LIBC_ARM
main_ARM_SOURCES := halve.c
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
# The half-band filter's 16 taps unroll at -O3.
$(OUT)/main-arm/halve.c.o: ARM_CFLAGS += -O3
