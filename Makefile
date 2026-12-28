# SPDX-License-Identifier: GPL-3.0-only
SDK ?= ../repriseos/rvx-sdk
OUT ?= build
extensions := album-artists album-glow appearance balance bass-enhancement battery-percentage \
              channels chapter-marks chapter-menu clicker-modes codec compressor \
              cover-flow-antialiasing cover-flow-quick-scroll cover-grid crossfeed dsp dynamic-frame-rate equalizer eu-volume-limit extension-management \
              fatigue-reduction file-info firmware-fixes flac folder-sync hires-wav homebrew \
              iap-auth-bypass iap2 languages library-sorting \
              music-recap night-shift opus playback-log playback-queue progress-indicator \
              scripts sleep-timer sound-menu surround usb-audio-in usb-debug vorbis \
              wavpack

.PHONY: all $(extensions)
all: $(extensions) $(OUT)/assets.json

$(extensions):
	$(MAKE) -C extensions/$@ all SDK="$(abspath $(SDK))" OUT="$(abspath $(OUT))/.work/$@" \
	    $(if $(EAPP_SDK),EAPP_SDK="$(abspath $(EAPP_SDK))")
	@mkdir -p "$(OUT)/Extensions"
	cp "$(OUT)/.work/$@/$@.rvx" "$(OUT)/Extensions/$@.rvx"

# The bitmap assets of the core and every extension, for the theme tooling
# (themes/docs/catalog.md).
$(OUT)/assets.json: $(extensions)
	cat "$(abspath $(SDK))/assets.json" > $@
	@for extension in $(extensions); do \
	    $(PYTHON) "$(abspath $(SDK))/assets.py" extensions/$$extension/manifest.toml \
	        "$(OUT)/Extensions/$$extension.rvx" >> $@ || exit 1; \
	done

.PHONY: check check-credits
# Every extension credits its sources in a credits.toml. The SDK checks the
# file.
check: check-credits
	$(PYTHON) extensions/album-artists/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/album-glow/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/appearance/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/balance/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/bass-enhancement/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/battery-percentage/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/channels/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/codec/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/compressor/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/chapter-marks/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/chapter-menu/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/cover-flow-quick-scroll/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/cover-grid/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/crossfeed/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/dsp/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/equalizer/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/fatigue-reduction/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/file-info/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/flac/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/folder-sync/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/hires-wav/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/iap2/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/library-sorting/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/music-recap/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/opus/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/scripts/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/surround/tests/run.py "$(abspath $(SDK))"
	$(PYTHON) extensions/progress-indicator/tests/run.py "$(abspath $(SDK))"
	@mkdir -p "$(OUT)"
	cd extensions/vorbis && $(CC) -O2 -DROCKBOX -DCODEC_SIZE=0x80000 \
	    -Ilibtremor -Ilib -idirafter include -include codeclib.h \
	    tests/residue.c libtremor/bitwise.c libtremor/sharedbook.c libtremor/codebook.c \
	    -o "$(abspath $(OUT))/test-vorbis-residue"
	"$(OUT)/test-vorbis-residue"
	$(CC) $(TEST_FLAGS) $(call text_flags,night-shift) -Iextensions/shared \
	    extensions/night-shift/test.c -o "$(OUT)/test-night-shift"
	"$(OUT)/test-night-shift"
	$(CC) $(TEST_FLAGS) $(call text_flags,playback-log) extensions/playback-log/test.c \
	    -o "$(OUT)/test-playback-log"
	"$(OUT)/test-playback-log"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test.c -o "$(OUT)/test-firmware-fixes"
	"$(OUT)/test-firmware-fixes"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_music_fade.c -o "$(OUT)/test-music-fade"
	"$(OUT)/test-music-fade"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_title_clock.c -o "$(OUT)/test-title-clock"
	"$(OUT)/test-title-clock"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_accessory_wait.c -o "$(OUT)/test-accessory-wait"
	"$(OUT)/test-accessory-wait"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_clock_format.c -o "$(OUT)/test-clock-format"
	"$(OUT)/test-clock-format"
	$(CC) $(TEST_FLAGS) extensions/dynamic-frame-rate/test.c -o "$(OUT)/test-frame-rate"
	"$(OUT)/test-frame-rate"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_cover_arrival.c \
	    -o "$(OUT)/test-cover-arrival"
	"$(OUT)/test-cover-arrival"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_cover_motion.c -lm \
	    -o "$(OUT)/test-cover-motion"
	"$(OUT)/test-cover-motion"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_cover_motion_hooks.c -lm \
	    -o "$(OUT)/test-cover-motion-hooks"
	"$(OUT)/test-cover-motion-hooks"
	$(CC) $(TEST_FLAGS) extensions/cover-flow-antialiasing/test.c \
	    extensions/cover-flow-antialiasing/cover_edges_smooth.c -lm \
	    -o "$(OUT)/test-cover-edges"
	"$(OUT)/test-cover-edges"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_cover_tiles.c \
	    -o "$(OUT)/test-cover-tiles"
	"$(OUT)/test-cover-tiles"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_cover_flow_memory.c \
	    -o "$(OUT)/test-cover-flow-memory"
	"$(OUT)/test-cover-flow-memory"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_text_width.c -o "$(OUT)/test-text-width"
	"$(OUT)/test-text-width"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_dirty_parts.c -o "$(OUT)/test-dirty-parts"
	"$(OUT)/test-dirty-parts"
	$(CC) $(TEST_FLAGS) extensions/firmware-fixes/test_menu_cover.c -o "$(OUT)/test-menu-cover"
	"$(OUT)/test-menu-cover"
	$(CC) $(TEST_FLAGS) extensions/usb-audio-in/test.c extensions/usb-audio-in/uac.c \
	    -o "$(OUT)/test-usb-audio-in"
	"$(OUT)/test-usb-audio-in"
	$(CC) $(TEST_FLAGS) extensions/homebrew/test.c extensions/homebrew/cart.c \
	    -o "$(OUT)/test-homebrew"
	"$(OUT)/test-homebrew"
	$(CC) $(TEST_FLAGS) extensions/homebrew/zip_test.c extensions/homebrew/zip.c \
	    -o "$(OUT)/test-homebrew-zip"
	"$(OUT)/test-homebrew-zip"
	$(PYTHON) extensions/homebrew/arcade/tests/run.py \
	    "$(or $(EAPP_SDK),$(abspath ../eapp-sdk))"

# The NOTICE and LICENSE files beside each credits.toml are generated from it.
# `make credits` writes them; `make check-credits` fails when one differs.
credits_flags :=
.PHONY: credits
credits: credits_flags :=
credits: write-credits
check-credits: credits_flags := --check
check-credits: write-credits

.PHONY: write-credits
write-credits:
	@for extension in $(extensions); do \
	    $(PYTHON) "$(abspath $(SDK))/credits.py" write --kind extension \
	        extensions/$$extension/credits.toml $(credits_flags) || exit 1; \
	done
	@$(PYTHON) "$(abspath $(SDK))/credits.py" write --kind theme --name Classic \
	    --repository https://github.com/RepriseOS/extensions \
	    themes/themes/classic/credits.toml $(credits_flags)

check-credits:
	@for extension in $(extensions); do \
	    test -f extensions/$$extension/credits.toml || \
	        { echo "$$extension: no credits.toml"; exit 1; }; \
	    $(PYTHON) "$(abspath $(SDK))/credits.py" check --kind extension \
	        extensions/$$extension/credits.toml || exit 1; \
	done

PYTHON ?= python3
# The text ids and an English rv_text for a host test (extensions/shared/testtext.py).
text_flags = $$($(PYTHON) extensions/shared/testtext.py "$(abspath $(SDK))" \
    extensions/$(1) "$(abspath $(OUT))/.text/$(1)")
TEST_FLAGS := -std=c11 -I"$(abspath $(SDK))" -fsanitize=address,undefined \
              -fno-sanitize=alignment -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast
