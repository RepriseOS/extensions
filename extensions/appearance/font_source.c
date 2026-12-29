/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_source.h"
#include "ext.h"
#include "fonts.h"
#include "rv_libc.h"
#include "services.h"

/* Opens font `font` (0 regular, 1 bold) of bundled source `source` and places
 * it in *file: the file is the caller's to close. 0 without the asset. A font
 * without a bold asset draws bold text in its regular one. The font's table
 * directory gives its size, and its checksum stands for the font. `buffer`
 * holds RVT_HEADER_MAX_BYTES. */
static int font_asset(const char *source, uint32_t font, uint8_t *buffer,
                      struct rv_file **file, struct section *place)
{
    static const char prefix[] = "asset:font-", bold[] = "-bold";
    char name[sizeof prefix + RVT_ID_BYTES + sizeof bold];
    uint32_t n = sizeof prefix - 1;
    memcpy(name, prefix, n);
    for (source++; *source; source++)
        name[n++] = *source;
    memcpy(name + n, font == FONT_BOLD ? bold : "",
           font == FONT_BOLD ? sizeof bold : 1);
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

/* font_asset for a source of the font folder. A bold file that is gone or does
 * not open leaves bold text to the regular one. */
static int font_folder_font(const char *source, uint32_t font, uint8_t *buffer,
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

int theme_font(const char *source, uint32_t font, struct rv_file **file,
               struct section *place)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    const struct themed_service *themed;
    const char *family;
    if (source[0] == '@')
        return font_asset(source, font, header, file, place);
    if (source[0] == '/')
        return font_folder_font(source, font, header, file, place);
    if (!(themed = main_module->themed()))
        return 0;
    if (themed->theme_font(source, font, header, file, place, &family))
        return 1;
    return family && font_asset(family, font, header, file, place);
}
