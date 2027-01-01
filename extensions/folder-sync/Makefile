# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c $(addprefix engine/,folders.c tree.c fat.c hfs.c writes.c)
import_SOURCES := $(addprefix engine/,module.c files.c sync.c lists.c match.c tree.c fat.c writes.c folders.c hfs.c catalog.c order.c row.c writer.c install.c song.c art.c tags.c id3.c comments.c genres.c mp3.c mp4.c pcm.c)
# Work for each pixel or byte: ARM code takes a third of the time.
import_ARM_SOURCES := $(addprefix engine/,covers.c scale.c jpeg.c png.c records.c)
include $(SDK)/rv.mk
$(patsubst %,$(OUT)/import-arm/%.o,$(import_ARM_SOURCES)): ARM_CFLAGS += -O2
