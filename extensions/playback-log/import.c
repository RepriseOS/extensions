/* SPDX-License-Identifier: GPL-3.0-only */

/* Imports the config file of an earlier version. Loaded for the import alone, at the
 * boot that finds no stored Format, or at a later settings change when that failed. */

#include "columns.h"
#include "modules.h"
#include "native.h"
#include "playback_log_config.h"
#include "rv_api.h"
#include "rv_libc.h"

rv_extension_handle self; /* not static: the host test's generated header declares it */

/* The config files of earlier versions, imported once. */
static const char *const config_paths[] = {
    "/Reprise/playback-log.cfg",
    "iPod_Control\\Device\\playback-log.cfg",
};

/* Keeps what the user stored before the import found memory. */
static void store(uint16_t key, uint8_t type, const void *value, uint32_t bytes)
{
    uint8_t stored[PLAYBACK_LOG_COLUMN_COUNT];
    if (!rv_setting_read(self, key, stored, sizeof stored))
        rv_setting_write(self, key, type, value, bytes);
}

static void store_int(uint16_t key, uint8_t type, int32_t value)
{
    store(key, type, &value, sizeof value);
}

/* Imports the playback-log.cfg of an earlier version and deletes it. Format is written
 * last, so no reboot imports a file the delete left behind. A file that fails to open or
 * read is tried again on the next load. A file over 1 KiB gives the defaults and stays,
 * as earlier versions ignored it. */
static void import_file(void)
{
    struct osos_path path;
    void *file;
    int found = 0, imported = 0;
    for (unsigned i = 0; !found && i < 2; i++) {
        osos_path_init(&path, config_paths[i]);
        int error = osos_file_open(&path, 1, &file);
        /* Only FileError_NotFound means the file is absent. */
        if (error && error != (int)FileError_NotFound)
            return;
        found = !error;
    }
    struct playback_log_config config;
    playback_log_config_parse(&config, NULL, 0);
    if (found) {
        char data[PLAYBACK_LOG_CONFIG_MAX + 1];
        uint32_t bytes = 0;
        int error = osos_file_read(file, data, sizeof data, &bytes);
        osos_file_close(file);
        /* An empty file reads as FileError_EndOfFile. */
        if (error && error != (int)FileError_EndOfFile)
            return;
        imported = bytes <= PLAYBACK_LOG_CONFIG_MAX;
        playback_log_config_parse(&config, data, bytes);
    }
    if (imported) {
        store_int(KEY_PODCASTS, RV_SETTING_TYPE_BOOL, config.podcasts);
        store_int(KEY_AUDIOBOOKS, RV_SETTING_TYPE_BOOL, config.audiobooks);
        uint32_t mask = 0;
        for (unsigned i = 0; i < config.column_count; i++)
            mask |= 1u << config.columns[i];
        if (config.column_count != PLAYBACK_LOG_COLUMN_COUNT)
            store_int(KEY_COLUMNS, RV_SETTING_TYPE_INT,
                      (int32_t)playback_log_setting_from_mask(mask));
        uint8_t listed[PLAYBACK_LOG_COLUMN_COUNT];
        playback_log_order_from_list(listed, config.columns, config.column_count);
        unsigned custom = 0;
        for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
            custom |= listed[i] != i;
        if (custom)
            store(KEY_ORDER, RV_SETTING_TYPE_BLOB, listed, sizeof listed);
    }
    store_int(KEY_FORMAT, RV_SETTING_TYPE_INT, config.format - 1);
    /* Asks the store to save the marker and the imported settings first. */
    rv_setting_flush();
    /* The /Reprise file wins over the old path's, which goes with it. */
    for (unsigned i = 0; imported && i < 2; i++) {
        osos_path_init(&path, config_paths[i]);
        osos_file_delete(&path);
    }
}

static const struct import_service import_table = {import_file};
static const struct rv_descriptor import_module = {.size = sizeof import_module,
                                                   .service = &import_table};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &import_module;
}
