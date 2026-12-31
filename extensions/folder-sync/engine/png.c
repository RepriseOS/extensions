// SPDX-License-Identifier: GPL-3.0-only
/* PNG, with Apple's copy of zlib. */
#include "picture.h"
#include "osos-2.0.5.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

/* As in zlib 1.2.3. */
struct z_stream_s {
    const unsigned char *next_in;
    unsigned avail_in;
    unsigned long total_in;
    unsigned char *next_out;
    unsigned avail_out;
    unsigned long total_out;
    const char *msg;
    void *state, *zalloc, *zfree, *opaque;
    int data_type;
    unsigned long adler, reserved;
};

enum { GRAY = 0, RGB = 2, PALETTE = 3, GRAY_ALPHA = 4, RGB_ALPHA = 6 };

struct png {
    struct bytes *in;
    const struct rows *rows;
    struct z_stream_s zip;
    uint32_t width, height, bits, kind, channels, each; /* each: bytes from one pixel to the next */
    uint32_t chunk;                                     /* what is left of the data chunk */
    int interlaced, clear_there;
    uint32_t clear[3]; /* the color that is transparent */
    unsigned char palette[256][4];
    unsigned char *now, *before, *line;
    unsigned char *whole; /* an interlaced picture */
};

static uint32_t get32(struct bytes *in)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int c = next_byte(in);
        v = v << 8 | (uint32_t)(c < 0 ? 0 : c);
    }
    return v;
}

static int skip(struct bytes *in, uint32_t n)
{
    while (n) {
        uint32_t part = (uint32_t)(in->end - in->at);
        part = part < n ? part : n;
        in->at += part;
        n -= part;
        if (n && next_byte(in) < 0) {
            return 1;
        }
        n -= n != 0;
    }
    return 0;
}

#define NAME(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))

/* The chunks before the pixels. */
static int read_head(struct png *p)
{
    static const unsigned char start[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    struct bytes *in = p->in;
    for (int i = 0; i < 8; i++) {
        if (next_byte(in) != start[i]) {
            return 1;
        }
    }
    for (int first = 1;; first = 0) {
        uint32_t length = get32(in), name = get32(in), used = 0;
        if (first != (name == NAME('I', 'H', 'D', 'R')) || length > INT32_MAX) {
            return 1;
        }
        if (first) {
            static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
            p->width = get32(in);
            p->height = get32(in);
            p->bits = (uint32_t)next_byte(in);
            p->kind = (uint32_t)next_byte(in);
            int packing = next_byte(in), filter = next_byte(in);
            p->interlaced = next_byte(in);
            used = 13;
            p->channels = p->kind < 7 ? channels[p->kind] : 0;
            int fits = p->bits == 8 || (p->bits == 16 && p->kind != PALETTE) ||
                       ((p->bits == 1 || p->bits == 2 || p->bits == 4) && p->channels == 1);
            if (length != 13 || !p->channels || !fits || packing || filter || p->interlaced < 0 ||
                p->interlaced > 1 || !p->width || !p->height || p->width > PICTURE_SIDE_MOST ||
                p->height > PICTURE_SIDE_MOST) {
                return 1;
            }
            p->each = (p->channels * p->bits + 7) / 8;
        } else if (name == NAME('P', 'L', 'T', 'E')) {
            for (; used + 3 <= length && used < 768; used += 3) {
                for (int i = 0; i < 3; i++) {
                    p->palette[used / 3][i] = (unsigned char)next_byte(in);
                }
            }
        } else if (name == NAME('t', 'R', 'N', 'S') && p->kind == PALETTE) {
            for (; used < length && used < 256; used++) {
                p->palette[used][3] = (unsigned char)next_byte(in);
            }
        } else if (name == NAME('t', 'R', 'N', 'S') && length == 2 * p->channels) {
            for (; used < length; used += 2) {
                uint32_t high = (uint32_t)next_byte(in) & 255;
                p->clear[used / 2] = high << 8 | ((uint32_t)next_byte(in) & 255);
            }
            p->clear_there = 1;
        } else if (name == NAME('I', 'D', 'A', 'T')) {
            p->chunk = length;
            return 0;
        } else if (name == NAME('I', 'E', 'N', 'D')) {
            return 1;
        }
        if (skip(in, length - used + 4)) {
            return 1;
        }
    }
}

/* n bytes out of the data chunks. */
static int unpack(struct png *p, unsigned char *out, uint32_t n)
{
    struct bytes *in = p->in;
    p->zip.next_out = out;
    p->zip.avail_out = n;
    while (p->zip.avail_out) {
        while (!p->chunk) {
            if (skip(in, 4)) {
                return 1;
            }
            p->chunk = get32(in);
            if (get32(in) != NAME('I', 'D', 'A', 'T')) {
                return 1;
            }
        }
        if (in->at == in->end && !in->more(in)) {
            return 1;
        }
        uint32_t part = (uint32_t)(in->end - in->at);
        part = part < p->chunk ? part : p->chunk;
        p->zip.next_in = in->at;
        p->zip.avail_in = part;
        int r = Zlib_Inflate(&p->zip, 0);
        part -= p->zip.avail_in;
        in->at += part;
        p->chunk -= part;
        if ((r && r != 1) || (r == 1 && p->zip.avail_out)) {
            return 1;
        }
    }
    return 0;
}

static unsigned char nearest(int a, int b, int c)
{
    int x = b - c, y = a - c, z = x + y;
    x = x < 0 ? -x : x;
    y = y < 0 ? -y : y;
    z = z < 0 ? -z : z;
    return (unsigned char)(x <= y && x <= z ? a : y <= z ? b : c);
}

static int undo_filter(unsigned char *p, const unsigned char *up, uint32_t n, uint32_t each, uint32_t filter)
{
    switch (filter) {
    case 0:
        break;
    case 1:
        for (uint32_t i = each; i < n; i++) {
            p[i] = (unsigned char)(p[i] + p[i - each]);
        }
        break;
    case 2:
        for (uint32_t i = 0; i < n; i++) {
            p[i] = (unsigned char)(p[i] + up[i]);
        }
        break;
    case 3:
        for (uint32_t i = 0; i < n; i++) {
            p[i] = (unsigned char)(p[i] + ((up[i] + (i < each ? 0 : p[i - each])) >> 1));
        }
        break;
    case 4:
        for (uint32_t i = 0; i < n; i++) {
            p[i] = (unsigned char)(p[i] + (i < each ? up[i] : nearest(p[i - each], up[i], up[i - each])));
        }
        break;
    default:
        return 1;
    }
    return 0;
}

/* What is transparent becomes white. */
static void put_pixel(unsigned char *out, uint32_t r, uint32_t g, uint32_t b, uint32_t alpha)
{
    uint32_t v[3] = {r, g, b};
    for (int i = 0; i < 3; i++) {
        out[i] = (unsigned char)(alpha == 255 ? v[i] : (v[i] * alpha + 255 * (255 - alpha) + 127) / 255);
    }
}

static uint32_t sample(const struct png *p, uint32_t i)
{
    const unsigned char *row = p->now + 1;
    if (p->bits == 8) {
        return row[i];
    }
    if (p->bits == 16) {
        return (uint32_t)row[2 * i] << 8 | row[2 * i + 1];
    }
    uint32_t bit = i * p->bits;
    return row[bit >> 3] >> (8 - p->bits - (bit & 7)) & ((1u << p->bits) - 1);
}

static void put_row(const struct png *p, unsigned char *out, uint32_t width, uint32_t step)
{
    static const uint8_t factor[9] = {0, 255, 85, 0, 17, 0, 0, 0, 1};
    if (p->kind == RGB && p->bits == 8 && step == 3 && !p->clear_there) {
        memcpy(out, p->now + 1, width * 3);
        return;
    }
    for (uint32_t x = 0; x < width; x++, out += step) {
        uint32_t v[4], n = p->channels;
        for (uint32_t i = 0; i < n; i++) {
            v[i] = sample(p, x * n + i);
        }
        if (p->kind == PALETTE) {
            const unsigned char *c = p->palette[v[0]];
            put_pixel(out, c[0], c[1], c[2], c[3]);
            continue;
        }
        int clear = p->clear_there;
        for (uint32_t i = 0; i < n; i++) {
            clear = clear && v[i] == p->clear[i];
            v[i] = p->bits == 16 ? v[i] >> 8 : v[i] * factor[p->bits];
        }
        uint32_t alpha = clear ? 0 : n == 2 ? v[1] : n == 4 ? v[3] : 255;
        put_pixel(out, v[0], v[n < 3 ? 0 : 1], v[n < 3 ? 0 : 2], alpha);
    }
}

static int read_row(struct png *p, uint32_t width)
{
    uint32_t n = (width * p->channels * p->bits + 7) / 8;
    unsigned char *last = p->before;
    p->before = p->now;
    p->now = last;
    return unpack(p, p->now, n + 1) || undo_filter(p->now + 1, p->before + 1, n, p->each, p->now[0]);
}

static enum picture_result read_pixels(struct png *p)
{
    if (!p->interlaced) {
        for (uint32_t y = 0; y < p->height; y++) {
            if (read_row(p, p->width)) {
                return PICTURE_BAD;
            }
            put_row(p, p->line, p->width, 3);
            p->rows->row(p->rows->handle, p->line);
        }
        return PICTURE_OK;
    }
    static const uint8_t passes[7][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                         {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
    for (int i = 0; i < 7; i++) {
        const uint8_t *a = passes[i];
        uint32_t width = (p->width + a[2] - 1 - a[0]) / a[2];
        memset(p->now, 0, p->width * p->each + 1);
        for (uint32_t y = a[1]; width && y < p->height; y += a[3]) {
            if (read_row(p, width)) {
                return PICTURE_BAD;
            }
            put_row(p, p->whole + (y * p->width + a[0]) * 3, width, 3u * a[2]);
        }
    }
    for (uint32_t y = 0; y < p->height; y++) {
        p->rows->row(p->rows->handle, p->whole + y * p->width * 3);
    }
    return PICTURE_OK;
}

enum picture_result png_read(struct bytes *in, const struct heap *heap, const struct rows *rows)
{
    struct png *p = heap->alloc(heap->handle, sizeof *p);
    unsigned char *memory = NULL, *whole = NULL;
    enum picture_result r = PICTURE_BAD;
    if (!p) {
        return PICTURE_MEMORY;
    }
    memset(p, 0, sizeof *p);
    for (int i = 0; i < 256; i++) {
        p->palette[i][3] = 255;
    }
    p->in = in;
    p->rows = rows;
    if (!read_head(p) && !rows->size(rows->handle, p->width, p->height)) {
        uint32_t row = p->width * p->each + 1;
        memory = heap->alloc(heap->handle, 2 * row + p->width * 3);
        int large = p->interlaced && p->width * p->height * 3 > PICTURE_BYTES_MOST;
        if (memory && p->interlaced && !large) {
            whole = heap->alloc(heap->handle, p->width * p->height * 3);
        }
        int opened = memory && (whole || !p->interlaced);
        if (opened) {
            int error = Zlib_InflateInit(&p->zip, "1.2.3", sizeof p->zip);
            opened = !error;
        }
        r = large ? PICTURE_BAD : PICTURE_MEMORY;
        if (opened) {
            memset(memory, 0, 2 * row);
            p->now = memory;
            p->before = memory + row;
            p->line = memory + 2 * row;
            p->whole = whole;
            r = read_pixels(p);
            Zlib_InflateEnd(&p->zip);
        }
    }
    if (memory) {
        heap->release(heap->handle, memory);
    }
    if (whole) {
        heap->release(heap->handle, whole);
    }
    heap->release(heap->handle, p);
    return r;
}
