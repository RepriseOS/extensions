# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c flac.c libffmpegFLAC/decoder.c
# Rockbox's LPC filters, Rice decoder and decorrelation, written in ARM assembly; the frame CRC-16
# runs over every byte of a frame (crc16.c says why ARM).
main_ARM_SOURCES := libffmpegFLAC/arm.S crc16.c
EXTRA_CFLAGS := -Iinclude -IlibffmpegFLAC
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
