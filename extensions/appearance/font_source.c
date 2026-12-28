/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_source.h"
#include "crc.h"
#include "ext.h"
#include "fonts.h"
#include "rv_libc.h"
#include "theme.h"

#define FONT_SOURCE(id) "@" #id,
const char *const font_bundled[FONT_BUNDLED] = {RVT_FONT_FAMILIES(FONT_SOURCE)};

const char *font_family(const uint8_t *header)
{
    const char *family = (const char *)header + RVT_HEADER_FONT_FAMILY;
    if (family[RVT_FONT_FAMILY_BYTES - 1])
        return NULL;
    for (uint32_t i = 0; i < FONT_BUNDLED; i++)
        if (!strcmp(family, font_bundled[i] + 1))
            return font_bundled[i];
    return NULL;
}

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

int font_asset(const char *source, uint32_t font, uint8_t *buffer, struct rv_file **file,
               struct section *place)
{
    static const char prefix[] = "asset:font-", bold[] = "-bold";
    char name[sizeof prefix + RVT_ID_BYTES + sizeof bold];
    uint32_t n = sizeof prefix - 1;
    memcpy(name, prefix, n);
    for (source++; *source; source++)
        name[n++] = *source;
    memcpy(name + n, font == FONT_BOLD ? bold : "", font == FONT_BOLD ? sizeof bold : 1);
    int opened = rv_file_open(self, name, RV_FILE_READ, file) == RV_OK;
    if (!opened && font == FONT_BOLD) {
        name[n] = 0;
        opened = rv_file_open(self, name, RV_FILE_READ, file) == RV_OK;
    }
    if (!opened)
        return 0;
    if (font_place_whole(*file, buffer, place))
        return 1;
    rv_file_close(self, *file);
    return 0;
}

int font_folder_open(const char *name, uint32_t length, struct rv_file **file)
{
    static const char folder[] = "content:" FONT_FOLDER "/";
    char path[sizeof folder + FONT_FILE_NAME_BYTES];
    if (!length || length >= FONT_FILE_NAME_BYTES)
        return 0;
    memcpy(path, folder, sizeof folder - 1);
    memcpy(path + sizeof folder - 1, name, length);
    path[sizeof folder - 1 + length] = 0;
    return rv_file_open(self, path, RV_FILE_READ, file) == RV_OK;
}

int font_folder_font(const char *source, uint32_t font, uint8_t *buffer,
                     struct rv_file **file, struct section *place)
{
    const char *regular = source + 1, *bold = regular;
    while (*bold && *bold != '/')
        bold++;
    uint32_t length = (uint32_t)(bold - regular);
    if (font == FONT_BOLD && *bold &&
        font_folder_open(bold + 1, strlen(bold + 1), file)) {
        if (font_place_whole(*file, buffer, place))
            return 1;
        rv_file_close(self, *file);
    }
    if (!font_folder_open(regular, length, file))
        return 0;
    if (font_place_whole(*file, buffer, place))
        return 1;
    rv_file_close(self, *file);
    return 0;
}
