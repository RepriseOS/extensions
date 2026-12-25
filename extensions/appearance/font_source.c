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

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

int font_asset(const char *source, uint32_t font, uint8_t *buffer, struct rv_file **file,
               struct section *place)
{
    static const char prefix[] = "font-", bold[] = "-bold";
    char name[sizeof prefix + RVT_ID_BYTES + sizeof bold];
    uint32_t n = sizeof prefix - 1, got = 0, end = 0;
    memcpy(name, prefix, n);
    for (source++; *source; source++)
        name[n++] = *source;
    memcpy(name + n, font == FONT_BOLD ? bold : "", font == FONT_BOLD ? sizeof bold : 1);
    int opened = rv_asset_open(self, name, file) == RV_OK;
    if (!opened && font == FONT_BOLD) {
        name[n] = 0;
        opened = rv_asset_open(self, name, file) == RV_OK;
    }
    if (!opened)
        return 0;
    if (rv_file_read(self, *file, buffer, RVT_HEADER_MAX_BYTES, &got) == RV_OK &&
        got > 12) {
        uint32_t directory = 12 + 16 * ((uint32_t)buffer[4] << 8 | buffer[5]);
        if (directory <= got) {
            for (uint32_t at = 12; at < directory; at += 16) {
                uint32_t table = be32(buffer + at + 8) + be32(buffer + at + 12);
                if (table > end)
                    end = table;
            }
            place->offset = 0;
            place->bytes = end;
            place->crc = ~crc32_update(0xffffffffu, buffer, directory);
            if (end && end <= RVT_FONT_MAX)
                return 1;
        }
    }
    rv_file_close(self, *file);
    return 0;
}
