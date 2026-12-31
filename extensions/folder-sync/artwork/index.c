/* SPDX-License-Identifier: GPL-3.0-only */

#include "internal.h"

static uint32_t get(const uint8_t *p)
{
    uint32_t value;

    memcpy(&value, p, 4);
    return value;
}

static void put(uint8_t *p, uint32_t value)
{
    memcpy(p, &value, 4);
}

static void node(uint8_t *p, const char *type, uint32_t length, uint32_t extent)
{
    memset(p, 0, length);
    memcpy(p, type, 4);
    put(p + 4, length);
    put(p + 8, extent);
}

uint32_t empty_index(uint8_t *db)
{
    uint32_t size = 132 + 3 * (96 + 92) + FORMATS * 124;
    uint8_t *s;

    node(db, "mhfd", 132, size);
    put(db + 16, 6);
    put(db + 20, 3);
    put(db + 28, 100);
    put(db + 48, 2);
    s = db + 132;

    for (int i = 1; i <= 3; i++, s += 188) {
        node(s, "mhsd", 96, 188 + (i == 3 ? FORMATS * 124 : 0));
        put(s + 12, i);
        const char *tags[] = {"mhli", "mhla", "mhlf"};
        node(s + 96, tags[i - 1], 92, i == 3 ? FORMATS : 0);
    }

    for (int i = 0; i < FORMATS; i++, s += 124) {
        node(s, "mhif", 124, 124);
        put(s + 16, art_format[i]);
        put(s + 20, art_side[i] * art_side[i] * 2);
    }

    return size;
}

static int read_artwork_row(struct layout *out, unsigned *formats, uint32_t kind, const uint8_t *row)
{
    uint32_t id = get(row + 16);

    if (kind == 1) {
        if (memcmp(row, "mhii", 4) || id >= 0x7fffffff) {
            return 0;
        }
        if (id >= out->next) {
            out->next = id + 1;
        }
        return 1;
    }
    if (memcmp(row, "mhif", 4)) {
        return 0;
    }

    for (int i = 0; i < FORMATS; ++i) {
        unsigned bytes;
        unsigned height;

        if (id != art_format[i]) {
            continue;
        }

        bytes = get(row + 20);
        height = art_side[i];
        /* Some Classic databases use a 56 by 55 small thumbnail. */
        if (id == ArtworkFormatId_1061 && bytes == 56 * 55 * 2) {
            height = 55;
        }
        if ((*formats & (1u << i)) || bytes != art_side[i] * height * 2) {
            ls_diagnostic("artwork format=%u bytes=%u duplicate=%u", id, bytes, (*formats >> i) & 1);
            return 0;
        }

        out->height[i] = height;
        *formats |= 1u << i;
    }
    return 1;
}

/* Preserve unknown formats. Only append when the Classic full-size
 * thumbnail and a smaller rendition are both available. */
int artwork_layout(struct reader *src, struct layout *out)
{
    uint32_t bytes = src->size;
    const uint8_t *db = window_at(src, 0, 52);
    unsigned seen, formats;
    uint32_t p;

    if (db == NULL || memcmp(db, "mhfd", 4) || get(db + 8) != bytes || get(db + 20) != 3) {
        return 0;
    }

    seen = 0;
    formats = 0;
    out->next = get(db + 28);
    if (out->next < 100) {
        out->next = 100;
    }

    p = get(db + 4);
    if (p < 52 || p > bytes) {
        return 0;
    }

    while (p < bytes) {
        const uint8_t *s = window_at(src, p, 16);
        uint32_t h, len, kind;
        const uint8_t *list;
        uint32_t start, count;
        uint32_t off;

        if (s == NULL || memcmp(s, "mhsd", 4)) {
            return 0;
        }

        h = get(s + 4);
        len = get(s + 8);
        kind = get(s + 12);
        if (len > bytes - p || h < 16 || h > len || len - h < 12 || kind < 1 || kind > 3) {
            return 0;
        }

        list = window_at(src, p + h, 12);
        if (list == NULL) {
            return 0;
        }

        start = get(list + 4);
        count = get(list + 8);
        if (start < 12 || start > len - h || seen & (1u << kind)) {
            return 0;
        }

        seen |= 1u << kind;
        if (kind == 1) {
            if (memcmp(list, "mhli", 4)) {
                return 0;
            }
            out->section = p;
            out->length = len;
            out->list = p + h;
            out->count = count;
            out->end = p + len;
        }
        if (kind == 2 && (count || memcmp(list, "mhla", 4))) {
            return 0;
        }
        if (kind == 3 && memcmp(list, "mhlf", 4)) {
            return 0;
        }

        off = h + start;
        for (uint32_t j = 0; j < count; ++j) {
            const uint8_t *row = window_at(src, p + off, 24);

            if (row == NULL || len - off < 24 || get(row + 8) < 24 || get(row + 8) > len - off) {
                return 0;
            }
            if (!read_artwork_row(out, &formats, kind, row)) {
                return 0;
            }
            off += get(row + 8);
        }
        if (off != len) {
            return 0;
        }

        p += len;
    }
    if (formats != 15) {
        ls_diagnostic("artwork sections=%u classic_formats=%u", seen, formats);
    }

    return seen == 14 && (formats & 2) && (formats & 13) && out->next < 0x7fffffff - MAX_COVERS;
}

unsigned build_image_record(uint8_t *row, const struct cover *c, struct shard *art_files, unsigned index)
{
    unsigned children;
    uint8_t *p;
    unsigned bytes;

    node(row, "mhii", 152, 0);
    children = 1;
    put(row + 16, c->id);
    memcpy(row + 20, c->owner, 8);
    put(row + 48, c->size);
    p = row + 152;

    for (int i = 0; i < FORMATS; ++i) {
        unsigned namesize;
        unsigned padding;
        unsigned record;
        unsigned size;

        if (!art_files[i].height) {
            continue;
        }

        ++children;
        namesize = 2 * strlen(art_files[i].name);
        padding = (4 - namesize % 4) % 4;
        record = 36 + namesize + padding;
        size = art_side[i] * art_files[i].height * 2;
        node(p, "mhod", 24, 100 + record);
        put(p + 12, 2);
        p += 24;
        node(p, "mhni", 76, 76 + record);
        put(p + 12, 1);
        put(p + 16, art_format[i]);
        put(p + 20, index * size);
        put(p + 24, size);
        put(p + 32, art_files[i].height | (art_side[i] << 16));
        put(p + 40, size);
        p += 76;
        node(p, "mhod", record, record);
        put(p + 4, 24);
        put(p + 12, 3 | (padding << 24));
        put(p + 24, namesize);
        put(p + 28, 2);
        for (unsigned k = 0; k < namesize / 2; ++k) {
            p[36 + k * 2] = art_files[i].name[k];
        }
        p += record;
    }

    node(p, "mhod", 120, 120);
    put(p + 4, 24);
    put(p + 12, 6);
    node(p + 24, "mhaf", 96, 60);
    bytes = p + 120 - row;
    put(row + 12, children);
    put(row + 8, bytes);
    return bytes;
}
