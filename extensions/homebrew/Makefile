# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c carts.c cart.c arcade.c packages.c zip.c

# The asset `arcade` is an eApp of its own, built with the eApp SDK. main.c
# offers the calls of the SDK's eapp_reprise_abi.h.
EAPP_SDK ?= $(abspath ../../../eapp-sdk)
EXTRA_CFLAGS := -I$(EAPP_SDK)
arcade/arcade.bin: FORCE
	@test -f "$(EAPP_SDK)/eapp.mk" || \
	    { echo "Set EAPP_SDK to a checkout of RepriseOS/eapp-sdk (eapp-sdk.lock)"; exit 1; }
	$(MAKE) -C arcade SDK="$(EAPP_SDK)" OUT="$(abspath $(OUT))/arcade" \
	    "$(abspath $(OUT))/arcade/arcade.image"
	cmp -s "$(OUT)/arcade/arcade.image" $@ || cp "$(OUT)/arcade/arcade.image" $@
.PHONY: FORCE

include $(SDK)/rv.mk
