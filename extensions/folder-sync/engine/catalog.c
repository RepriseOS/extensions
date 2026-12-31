// SPDX-License-Identifier: GPL-3.0-only
#include "catalog.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

struct cursor {
    struct source file;
    struct workspace *work;
    uint32_t base, available;
    enum result error;
};

/* All requests fit one window. Reload at the requested position on a straddle. */
static const unsigned char *view(struct cursor *c, uint32_t pos, uint32_t n, uint32_t limit)
{
    if (pos > limit || n > limit - pos || n > BLOCK_BYTES) {
        return NULL;
    }
    if (pos < c->base || pos - c->base > c->available || n > c->available - (pos - c->base)) {
        uint32_t count = c->file.size - pos;
        if (count > BLOCK_BYTES) {
            count = BLOCK_BYTES;
        }
        if (c->file.read(c->file.handle, pos, c->work->block, count)) {
            c->error = IO_ERROR;
            return NULL;
        }
        c->base = pos;
        c->available = count;
    }
    return c->work->block + (pos - c->base);
}

static uint32_t word(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

struct chunk {
    uint32_t body, end, kind;
};

static const unsigned char *chunk(struct cursor *c, uint32_t at, uint32_t limit, const char *tag,
                                  uint32_t minimum, struct chunk *out)
{
    const unsigned char *p = view(c, at, minimum, limit);
    if (!p || memcmp(p, tag, 4)) {
        return NULL;
    }
    uint32_t header = word(p + 4), total = word(p + 8);
    if (header < minimum || header > total || total > limit - at) {
        return NULL;
    }
    *out = (struct chunk){at + header, at + total, word(p + 12)};
    return p;
}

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

static int tracks(struct cursor *c, struct chunk section, visit_track visit, void *ctx)
{
    uint32_t at = section.body;
    const unsigned char *p = view(c, at, 12, section.end);
    if (!p || memcmp(p, "mhlt", 4)) {
        return 0;
    }
    uint32_t header = word(p + 4), count = word(p + 8);
    if (header < 12 || header > section.end - at) {
        return 0;
    }
    at += header;
    struct track *row = &c->work->row;
    while (count--) {
        struct chunk item;
        p = chunk(c, at, section.end, "mhit", 40, &item);
        if (!p) {
            return 0;
        }
        row->offset = at;
        row->length = item.end - at;
        row->id = word(p + 16);
        row->modified = word(p + 32);
        row->size = word(p + 36);
        row->path[0] = 0;
        at = item.body;
        for (uint32_t i = 0; i < item.kind; ++i) {
            struct chunk field;
            if (!chunk(c, at, item.end, "mhod", 16, &field)) {
                return 0;
            }
            if (field.kind == 2) {
                p = view(c, field.body, 16, field.end);
                if (!p || word(p) != 1 || row->path[0]) {
                    return 0;
                }
                uint32_t bytes = word(p + 4);
                p = view(c, field.body + 16, bytes, field.end);
                if (!p || !location(row->path, p, bytes)) {
                    return 0;
                }
            }
            at = field.end;
        }
        if (at != item.end) {
            return 0;
        }
        if (visit(ctx, row)) {
            c->error = STOPPED;
            return 0;
        }
    }
    return at == section.end;
}

enum result catalog_read(struct source input, struct workspace *work, visit_track visit, void *ctx)
{
    struct cursor c = {input, work, 0, 0, INVALID};
    struct chunk root;
    const unsigned char *p = chunk(&c, 0, input.size, "mhbd", 24, &root);
    if (!p || root.end != input.size) {
        return c.error;
    }
    uint32_t count = word(p + 20), at = root.body;
    int seen = 0;
    while (count--) {
        struct chunk section;
        if (!chunk(&c, at, root.end, "mhsd", 16, &section)) {
            return c.error;
        }
        if (section.kind == 1) {
            if (seen || !tracks(&c, section, visit, ctx)) {
                return c.error;
            }
            seen = 1;
        }
        at = section.end;
    }
    return seen && at == root.end ? COMPLETE : INVALID;
}

/* Adler-32 over the byte stream. Limit the second accumulator before overflow. */
static uint32_t checksum(uint32_t sum, const unsigned char *p, uint32_t bytes)
{
    uint32_t a = sum & 65535, b = sum >> 16;
    while (bytes) {
        uint32_t n = bytes > 5552 ? 5552 : bytes;
        bytes -= n;
        while (n--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return a | (b << 16);
}

static void put(unsigned char *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

static void emit(struct cache_writer *w, const void *p, uint32_t n)
{
    if (!w->failed) {
        w->failed = w->append(w->handle, p, n);
        w->sum = checksum(w->sum, p, n);
    }
}

void cache_begin(struct cache_writer *w, struct snapshot db, void *handle,
                 int (*append)(void *, const void *, uint32_t))
{
    *w = (struct cache_writer){handle, append, 1, 0, 0};
    unsigned char header[8] = {'F', 'S', 'I', 1};
    put(header + 4, db.size);
    emit(w, header, sizeof header);
    emit(w, db.generation, sizeof db.generation);
}

int cache_record(void *ctx, const struct track *row)
{
    struct cache_writer *w = ctx;
    unsigned char data[24];
    uint32_t length = strlen(row->path);
    put(data, row->offset);
    put(data + 4, row->length);
    put(data + 8, row->id);
    put(data + 12, row->modified);
    put(data + 16, row->size);
    put(data + 20, length);
    emit(w, data, sizeof data);
    if (length) {
        emit(w, row->path, length);
    }
    w->count++;
    /* A full cache volume must not cancel a library read. */
    return 0;
}

int cache_finish(struct cache_writer *w)
{
    unsigned char footer[8];
    put(footer, w->count);
    put(footer + 4, w->sum);
    emit(w, footer, sizeof footer);
    return w->failed;
}

static int safe_path(const unsigned char *p, uint32_t n)
{
    if (!n) {
        return 1;
    }
    uint32_t start = 0;
    for (uint32_t i = 0; i <= n; ++i) {
        if (i == n || p[i] == '/') {
            if (i == start ||
                (p[start] == '.' && (i - start == 1 || (i - start == 2 && p[start + 1] == '.')))) {
                return 0;
            }
            start = i + 1;
        } else if (!p[i] || p[i] == '\\' || p[i] == ':') {
            return 0;
        }
    }
    return 1;
}

enum result cache_read(struct source file, struct workspace *work, struct snapshot db, visit_track visit,
                       void *ctx)
{
    if (file.size < 48) {
        return INVALID;
    }
    struct cursor c = {file, work, 0, 0, INVALID};
    uint32_t end = file.size - 8, at = 40, count = 0, previous = 0;
    const unsigned char *p = view(&c, 0, 40, end);
    if (!p || memcmp(p, "FSI\1", 4) || word(p + 4) != db.size || memcmp(p + 8, db.generation, 32)) {
        return c.error;
    }
    uint32_t sum = checksum(1, p, 40);
    while (at < end) {
        p = view(&c, at, 24, end);
        if (!p) {
            return c.error;
        }
        struct track *row = &work->row;
        row->offset = word(p);
        row->length = word(p + 4);
        row->id = word(p + 8);
        row->modified = word(p + 12);
        row->size = word(p + 16);
        uint32_t n = word(p + 20);
        if (row->offset < previous || row->offset > db.size || row->length < 40 ||
            row->length > db.size - row->offset || n >= PATH_BYTES) {
            return INVALID;
        }
        previous = row->offset + row->length;
        sum = checksum(sum, p, 24);
        at += 24;
        p = view(&c, at, n, end);
        if (!p || !safe_path(p, n)) {
            return c.error;
        }
        sum = checksum(sum, p, n);
        memcpy(row->path, p, n);
        row->path[n] = 0;
        if (visit(ctx, row)) {
            return STOPPED;
        }
        at += n;
        ++count;
    }
    p = view(&c, end, 8, file.size);
    return p && word(p) == count && word(p + 4) == sum ? COMPLETE : c.error;
}
