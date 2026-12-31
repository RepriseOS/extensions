# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c media.c route.c trace.c requests.c rates.c protocol.c link.c control.c session.c artwork.c jpeg.c
include $(SDK)/rv.mk
# The tests also use functions the module does not call. The link drops those.
$(addprefix $(OUT)/main/,protocol.c.o link.c.o requests.c.o): CFLAGS += -ffunction-sections
