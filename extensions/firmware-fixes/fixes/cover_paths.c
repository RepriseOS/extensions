/* SPDX-License-Identifier: GPL-3.0-only */

/* A cover's record names the file that holds its thumbnail. For every cover
 * Apple checks the library folder and that file on the disk before it reads
 * the thumbnail. One check looks the whole path up five times and goes
 * through the entries of each folder.
 *
 * The covers of a library share a few files. This checks a file once and
 * remembers a hash of its path. The path itself is built each time. Reading a
 * file that has gone since then fails when Apple opens it. */

#include "../fix.h"
#include "osos-2.0.5.h"

enum { LEGACY_PATH_BYTES = 258, FILES = 8 };

static uint32_t found[FILES];
static uint8_t oldest;

/* Appends a name with ':' between its parts to the path. Returns the hash of
 * the path, or 0 when the name is not plain ASCII or too long. */
static uint32_t append(uint8_t *path, const uint16_t *name, uint32_t chars)
{
    uint8_t *text = path + LegacyPath_text, *end = path + LEGACY_PATH_BYTES - 1;
    uint32_t hash = 0x811c9dc5 ^ *path;
    for (; *text; text++) {
        if (text == end)
            return 0;
        hash = (hash ^ *text) * 0x01000193;
    }
    if (chars >= (uint32_t)(end - text))
        return 0;
    for (const uint16_t *stop = name + chars; name < stop; name++) {
        uint32_t c = *name;
        if (c == 0 || c >= 0x80)
            return 0;
        *text = (uint8_t)(c == ':' ? '\\' : c);
        hash = (hash ^ *text++) * 0x01000193;
    }
    *text = 0;
    return hash;
}

static int is_found(uint32_t hash)
{
    for (int i = 0; i < FILES; i++)
        if (found[i] == hash)
            return 1;
    return 0;
}

static uint32_t on_find(const void *folder, const uint16_t *name, uint32_t chars,
                        void *path, const void *next)
{
    uint32_t hash = 0;
    if (folder && name && path) {
        for (int i = 0; i < LEGACY_PATH_BYTES / 2; i++)
            ((uint16_t *)path)[i] = ((const uint16_t *)folder)[i];
        hash = append(path, name, chars);
        if (hash && is_found(hash))
            return 0;
    }
    uint32_t error = rv_hook_next(next, (uint32_t)folder, (uint32_t)name, chars,
                                  (uint32_t)path, 0, 0);
    if (!error && hash) {
        found[oldest] = hash;
        oldest = (oldest + 1) % FILES;
    }
    return error;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ArtworkThumb_ResolveFilePath_Find_call, on_find),
};

const struct fix cover_paths = FIX(hooks);
