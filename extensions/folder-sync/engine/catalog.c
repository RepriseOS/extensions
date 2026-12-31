// SPDX-License-Identifier: GPL-3.0-only
#include "catalog.h"
#include "records.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

static int location(char *out, const unsigned char *p, uint32_t bytes)
{
    if (bytes < 4 || bytes % 2 || p[0] != ':' || p[1]) {
        return 0;
    }
    size_t used = 0, start = 0;
    for (uint32_t i = 2; i < bytes; i += 2) {
        uint32_t cp = p[i] | p[i + 1] << 8;
        if (cp >= 0xd800 && cp <= 0xdfff) {
            if (cp >= 0xdc00 || bytes - i < 4) {
                return 0;
            }
            i += 2;
            uint32_t low = p[i] | p[i + 1] << 8;
            if (low < 0xdc00 || low > 0xdfff) {
                return 0;
            }
            cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
        }
        if (!cp || cp == '/' || cp == '\\') {
            return 0;
        }
        if (cp == ':') {
            if (used == start ||
                (out[start] == '.' && (used == start + 1 || (used == start + 2 && out[start + 1] == '.')))) {
                return 0;
            }
            start = used + 1;
            cp = '/';
        }
        unsigned n = cp < 128 ? 1 : cp < 2048 ? 2 : cp < 65536 ? 3 : 4;
        if (used + n >= PATH_BYTES) {
            return 0;
        }
        for (unsigned j = n - 1; j; --j) {
            out[used + j] = (char)(128 | (cp & 63));
            cp >>= 6;
        }
        out[used] = (char)(cp | (n == 1 ? 0 : n == 2 ? 192 : n == 3 ? 224 : 240));
        used += n;
    }
    out[used] = 0;
    return used != start && strcmp(out + start, ".") && strcmp(out + start, "..");
}

/* Where the row ends, 0 on an error. */
static uint32_t read_row(struct cursor *c, uint32_t at, uint32_t end, struct track *row)
{
    struct record item;
    if (!record_open(c, at, end, "mhit", 0x9c, &item)) {
        return 0;
    }
    uint32_t head = item.body - at < ROW_KNOWN ? item.body - at : ROW_KNOWN;
    const unsigned char *p = record_view(c, at, head, item.end);
    if (!p) {
        return 0;
    }
    row->offset = at;
    row->length = item.end - at;
    row->id = word(p + 16);
    row->modified = word(p + 32);
    row->size = word(p + 36);
    row->persistent[0] = word(p + 0x70);
    row->persistent[1] = word(p + 0x74);
    row->ours = head == ROW_KNOWN && word(p + 0x258) == OUR_SONG;
    row->mark = row->ours ? word(p + 0x25c) : 0;
    row->sound = row->ours ? word(p + 0x260) : 0;
    row->art = head == ROW_KNOWN ? word(p + 0x160) : 0;
    row->path[0] = 0;
    at = item.body;
    for (uint32_t i = 0; i < item.kind; ++i) {
        struct record field;
        if (!record_open(c, at, item.end, "mhod", 16, &field)) {
            return 0;
        }
        if (field.kind == 2 && !row->path[0]) {
            p = record_view(c, field.body, 16, field.end);
            uint32_t bytes = p ? word(p + 4) : 0;
            p = p && word(p) == 1 ? record_view(c, field.body + 16, bytes, field.end) : NULL;
            /* A place no file can have: the row belongs to its program. */
            if (!p || !location(row->path, p, bytes)) {
                row->path[0] = 0;
            }
            if (c->error == IO_ERROR) {
                return 0;
            }
        }
        at = field.end;
    }
    return at == item.end ? at : 0;
}

void catalog_row(struct cursor *c, uint32_t at, struct track *row, visit_track visit, void *ctx)
{
    c->error = INVALID;
    if (read_row(c, at, c->file.size, row)) {
        visit(ctx, row);
    }
}

enum result catalog_read(struct cursor *c, uint32_t at, uint32_t end, struct track *row, visit_track visit,
                         void *ctx)
{
    c->error = INVALID;
    const unsigned char *p = record_view(c, at, 12, end);
    if (!p || memcmp(p, "mhlt", 4)) {
        return c->error;
    }
    uint32_t header = word(p + 4), count = word(p + 8);
    if (header < 12 || header > end - at) {
        return INVALID;
    }
    at += header;
    while (count--) {
        at = read_row(c, at, end, row);
        if (!at) {
            return c->error;
        }
        if (visit(ctx, row)) {
            return STOPPED;
        }
    }
    return at == end ? COMPLETE : INVALID;
}
