# SPDX-License-Identifier: GPL-3.0-only
# make SDK=/path/to/rvx-sdk            the extension
# make SDK=/path/to/rvx-sdk MAILBOX=1  emulator test build; never install it on a device
main_SOURCES := main.c
overlay_SOURCES := overlay.c
usb_SOURCES := usb.c
ifeq ($(MAILBOX),1)
EXTRA_CFLAGS += -DUSB_DEBUG_MAILBOX
endif
include $(SDK)/rv.mk
