/* SPDX-License-Identifier: GPL-3.0-only */

/* Finding a theme's file by its id. */

#include "ext.h"
#include "rv_libc.h"
#include "theme.h"

int theme_id_valid(const char *id)
{
    uint32_t n = 0;
    for (; n < RVT_ID_BYTES && id[n]; n++) {
        char c = id[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              (n && (c == '_' || c == '-'))))
            return 0;
    }
    if (!n || n > RVT_ID_BYTES - 1)
        return 0;
    for (; n < RVT_ID_BYTES; n++)
        if (id[n])
            return 0;
    return !!memcmp(id, THEME_RESERVED_ID, sizeof THEME_RESERVED_ID);
}

static void path_of(const char *id, char *path)
{
    memcpy(path, THEME_FOLDER "/", sizeof THEME_FOLDER);
    uint32_t n = sizeof THEME_FOLDER;
    while (*id)
        path[n++] = *id++;
    memcpy(path + n, THEME_SUFFIX, sizeof THEME_SUFFIX);
}

int theme_file_open(const char *id, struct rv_file **file)
{
    char path[sizeof THEME_FOLDER + RVT_ID_BYTES + sizeof THEME_SUFFIX];
    path_of(id, path);
    return rv_file_open(self, path, RV_FILE_READ, file) == RV_OK;
}

int look_file_open(const struct look *look, struct rv_file **file)
{
    if (look->id[0])
        return theme_id_valid(look->id) && theme_file_open(look->id, file);
    return rv_file_open(self, "asset:" THEME_RESERVED_ID, RV_FILE_READ, file) == RV_OK;
}
