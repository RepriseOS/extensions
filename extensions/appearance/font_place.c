/* SPDX-License-Identifier: GPL-3.0-only */

/* Font files as a whole, for the fonts and the folder module. */

#include "crc.h"
#include "ext.h"
#include "font_source.h"
#include "rv_libc.h"
#include "theme.h"

int font_place_whole(struct rv_file *file, uint8_t *buffer, struct section *place)
{
    uint32_t got = 0, end = 0, size = 0;
    if (rv_file_read(self, file, buffer, RVT_HEADER_MAX_BYTES, &got) != RV_OK ||
        got <= 12)
        return 0;
    uint32_t directory = 12 + 16 * be16(buffer + 4);
    if (directory > got)
        return 0;
    for (uint32_t at = 12; at < directory; at += 16) {
        uint32_t offset = be32(buffer + at + 8), bytes = be32(buffer + at + 12);
        if (offset > RVT_FONT_MAX || bytes > RVT_FONT_MAX - offset)
            return 0;
        if (offset + bytes > end)
            end = offset + bytes;
    }
    place->offset = 0;
    place->bytes = end;
    place->crc = ~crc32_update(0xffffffffu, buffer, directory);
    return end && rv_file_size(self, file, &size) == RV_OK && size >= end;
}

int font_folder_open(const char *name, uint32_t length, struct rv_file **file)
{
    char path[sizeof FONT_FOLDER + FONT_FILE_NAME_BYTES];
    if (!length || length >= FONT_FILE_NAME_BYTES)
        return 0;
    memcpy(path, FONT_FOLDER "/", sizeof FONT_FOLDER);
    memcpy(path + sizeof FONT_FOLDER, name, length);
    path[sizeof FONT_FOLDER + length] = 0;
    return rv_file_open(self, path, RV_FILE_READ, file) == RV_OK;
}
