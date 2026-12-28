# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c columns.c
import_SOURCES := import.c columns.c playback_log_config.c
# Each module keeps only the column functions and tables it uses.
EXTRA_CFLAGS := -ffunction-sections -fdata-sections
include $(SDK)/rv.mk
