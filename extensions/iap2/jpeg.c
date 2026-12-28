// SPDX-License-Identifier: GPL-3.0-only
/* A baseline JPEG encoder (ITU-T T.81): one scan, 4:2:0 chroma, the Annex K
 * example tables, a separable integer DCT. */

#include "jpeg.h"

/* Natural order index of each zig-zag position. */
static const uint8_t zigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* Annex K.1, natural order. */
static const uint8_t base_lum[64] = {
    16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
    14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
    18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99,
};
static const uint8_t base_chrom[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
};

/* Annex K.3: code counts by length 1 to 16, then the symbols. */
static const uint8_t dc_lum_bits[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t dc_chrom_bits[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t dc_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_lum_bits[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
static const uint8_t ac_chrom_bits[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
static const uint8_t ac_lum_vals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
    0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
    0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
    0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9,
    0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4,
    0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};
static const uint8_t ac_chrom_vals[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
    0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
    0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
    0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44,
    0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
    0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4,
    0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

/* 4096 * C(u) / 2 * cos((2x + 1) u pi / 16), C(0) = 1 / sqrt(2). */
static const int16_t basis[8][8] = {
    {1448, 1448, 1448, 1448, 1448, 1448, 1448, 1448},
    {2009, 1703, 1138, 400, -400, -1138, -1703, -2009},
    {1892, 784, -784, -1892, -1892, -784, 784, 1892},
    {1703, -400, -2009, -1138, 1138, 2009, 400, -1703},
    {1448, -1448, -1448, 1448, 1448, -1448, -1448, 1448},
    {1138, -2009, 400, 1703, -1703, -400, 2009, -1138},
    {784, -1892, 1892, -784, -784, 1892, -1892, 784},
    {400, -1138, 1703, -2009, 2009, -1703, 1138, -400},
};

struct huff {
    uint16_t code[256];
    uint8_t size[256];
};

struct writer {
    uint8_t *out;
    size_t capacity, used;
    uint32_t bits;
    unsigned count;
    int full;
};

struct encoder {
    struct writer w;
    struct huff dc[2], ac[2];
    uint8_t quant[2][64]; /* natural order */
    int prev_dc[3];
};

static void put_byte(struct writer *w, uint8_t b)
{
    if (w->used < w->capacity)
        w->out[w->used++] = b;
    else
        w->full = 1;
}

static void put_word(struct writer *w, unsigned v)
{
    put_byte(w, (uint8_t)(v >> 8));
    put_byte(w, (uint8_t)v);
}

/* `count` bits of `value`, most significant first, with a 0 after each 0xFF. */
static void put_bits(struct writer *w, uint32_t value, unsigned count)
{
    w->bits = w->bits << count | (value & ((1u << count) - 1u));
    w->count += count;
    while (w->count >= 8) {
        uint8_t b = (uint8_t)(w->bits >> (w->count - 8));
        put_byte(w, b);
        if (b == 0xff)
            put_byte(w, 0);
        w->count -= 8;
    }
}

/* Canonical codes from the counts by length (Annex C). */
static void build_huff(struct huff *h, const uint8_t *bits, const uint8_t *vals)
{
    unsigned code = 0, k = 0;
    for (unsigned len = 1; len <= 16; len++) {
        for (unsigned i = 0; i < bits[len - 1]; i++, k++) {
            h->code[vals[k]] = (uint16_t)code++;
            h->size[vals[k]] = (uint8_t)len;
        }
        code <<= 1;
    }
}

static void write_huff_table(struct writer *w, unsigned class_id, const uint8_t *bits,
                             const uint8_t *vals)
{
    unsigned n = 0;
    for (unsigned i = 0; i < 16; i++)
        n += bits[i];
    put_word(w, 0xffc4);
    put_word(w, 2 + 1 + 16 + n);
    put_byte(w, (uint8_t)class_id);
    for (unsigned i = 0; i < 16; i++)
        put_byte(w, bits[i]);
    for (unsigned i = 0; i < n; i++)
        put_byte(w, vals[i]);
}

/* The bit count of |v|, and the bits that carry v. */
static unsigned magnitude(int v, uint32_t *bits)
{
    unsigned a = (unsigned)(v < 0 ? -v : v), n = 0;
    while (a) {
        n++;
        a >>= 1;
    }
    *bits = (uint32_t)(v < 0 ? v - 1 : v);
    return n;
}

/* Transforms, quantises and writes one 8x8 block of samples 0 to 255. */
static void encode_block(struct encoder *e, const uint8_t block[64], unsigned table,
                         unsigned component)
{
    int32_t rows[64];
    for (unsigned y = 0; y < 8; y++)
        for (unsigned u = 0; u < 8; u++) {
            int32_t s = 0;
            for (unsigned x = 0; x < 8; x++)
                s += ((int32_t)block[y * 8 + x] - 128) * basis[u][x];
            rows[y * 8 + u] = (s + 256) >> 9; /* 3 fraction bits */
        }
    int coef[64];
    for (unsigned v = 0; v < 8; v++)
        for (unsigned u = 0; u < 8; u++) {
            int32_t s = 0;
            for (unsigned y = 0; y < 8; y++)
                s += rows[y * 8 + u] * basis[v][y];
            /* s is the coefficient times 2^15. */
            int32_t d = (int32_t)e->quant[table][v * 8 + u] << 15;
            int q = (int)(s >= 0 ? (s + d / 2) / d : -((-s + d / 2) / d));
            /* The tables code AC values of up to 10 bits. */
            coef[v * 8 + u] = (u || v) && (q > 1023 || q < -1023) ? (q > 0 ? 1023 : -1023) : q;
        }

    struct writer *w = &e->w;
    const struct huff *dc = &e->dc[table], *ac = &e->ac[table];
    uint32_t bits;
    int diff = coef[0] - e->prev_dc[component];
    e->prev_dc[component] = coef[0];
    unsigned n = magnitude(diff, &bits);
    put_bits(w, dc->code[n], dc->size[n]);
    if (n)
        put_bits(w, bits, n);
    unsigned run = 0;
    for (unsigned k = 1; k < 64; k++) {
        int c = coef[zigzag[k]];
        if (!c) {
            run++;
            continue;
        }
        for (; run >= 16; run -= 16)
            put_bits(w, ac->code[0xf0], ac->size[0xf0]);
        n = magnitude(c, &bits);
        unsigned sym = run << 4 | n;
        put_bits(w, ac->code[sym], ac->size[sym]);
        put_bits(w, bits, n);
        run = 0;
    }
    if (run)
        put_bits(w, ac->code[0], ac->size[0]);
}

static void rgb_at(const uint8_t *pixels, size_t row_bytes, unsigned width, unsigned height,
                   unsigned x, unsigned y, int *r, int *g, int *b)
{
    if (x >= width)
        x = width - 1;
    if (y >= height)
        y = height - 1;
    const uint8_t *p = pixels + y * row_bytes + x * 2;
    unsigned v = p[0] | (unsigned)p[1] << 8;
    unsigned r5 = v >> 11, g6 = v >> 5 & 63, b5 = v & 31;
    *r = (int)(r5 << 3 | r5 >> 2);
    *g = (int)(g6 << 2 | g6 >> 4);
    *b = (int)(b5 << 3 | b5 >> 2);
}

static uint8_t clamp255(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

size_t iap2_jpeg_scratch_bytes(void)
{
    return sizeof(struct encoder);
}

size_t iap2_jpeg_encode_rgb565(const uint8_t *pixels, size_t row_bytes, unsigned width,
                               unsigned height, unsigned quality, uint8_t *out,
                               size_t capacity, void *scratch)
{
    if (!pixels || !out || !scratch || !width || !height || width > 65535 || height > 65535)
        return 0;
    struct encoder *e = scratch;
    *e = (struct encoder){.w = {out, capacity, 0, 0, 0, 0}};
    if (quality < 1)
        quality = 1;
    if (quality > 100)
        quality = 100;
    unsigned scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
    for (unsigned i = 0; i < 64; i++) {
        unsigned l = (base_lum[i] * scale + 50) / 100, c = (base_chrom[i] * scale + 50) / 100;
        e->quant[0][i] = (uint8_t)(l < 1 ? 1 : l > 255 ? 255 : l);
        e->quant[1][i] = (uint8_t)(c < 1 ? 1 : c > 255 ? 255 : c);
    }
    build_huff(&e->dc[0], dc_lum_bits, dc_vals);
    build_huff(&e->dc[1], dc_chrom_bits, dc_vals);
    build_huff(&e->ac[0], ac_lum_bits, ac_lum_vals);
    build_huff(&e->ac[1], ac_chrom_bits, ac_chrom_vals);

    struct writer *w = &e->w;
    static const uint8_t jfif[] = {0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0,
                                   1,    1,    0,    0,    1, 0,  1,   0,   0};
    for (unsigned i = 0; i < sizeof jfif; i++)
        put_byte(w, jfif[i]);
    put_word(w, 0xffdb);
    put_word(w, 2 + 2 * 65);
    for (unsigned t = 0; t < 2; t++) {
        put_byte(w, (uint8_t)t);
        for (unsigned k = 0; k < 64; k++)
            put_byte(w, e->quant[t][zigzag[k]]);
    }
    put_word(w, 0xffc0);
    put_word(w, 17);
    put_byte(w, 8);
    put_word(w, height);
    put_word(w, width);
    put_byte(w, 3);
    static const uint8_t components[9] = {1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
    for (unsigned i = 0; i < 9; i++)
        put_byte(w, components[i]);
    write_huff_table(w, 0x00, dc_lum_bits, dc_vals);
    write_huff_table(w, 0x10, ac_lum_bits, ac_lum_vals);
    write_huff_table(w, 0x01, dc_chrom_bits, dc_vals);
    write_huff_table(w, 0x11, ac_chrom_bits, ac_chrom_vals);
    static const uint8_t sos[14] = {0xff, 0xda, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0};
    for (unsigned i = 0; i < sizeof sos; i++)
        put_byte(w, sos[i]);

    /* MCUs of 16x16: four Y blocks, then Cb and Cr from 2x2 averages. */
    for (unsigned my = 0; my < height && !w->full; my += 16)
        for (unsigned mx = 0; mx < width && !w->full; mx += 16) {
            uint8_t y[4][64], cb[64], cr[64];
            int sum_cb[64] = {0}, sum_cr[64] = {0};
            for (unsigned dy = 0; dy < 16; dy++)
                for (unsigned dx = 0; dx < 16; dx++) {
                    int r, g, b;
                    rgb_at(pixels, row_bytes, width, height, mx + dx, my + dy, &r, &g, &b);
                    int luma = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
                    y[(dy >> 3) * 2 + (dx >> 3)][(dy & 7) * 8 + (dx & 7)] = clamp255(luma);
                    unsigned c = (dy >> 1) * 8 + (dx >> 1);
                    sum_cb[c] += -11059 * r - 21709 * g + 32768 * b;
                    sum_cr[c] += 32768 * r - 27439 * g - 5329 * b;
                }
            for (unsigned i = 0; i < 64; i++) {
                cb[i] = clamp255(((sum_cb[i] + (1 << 17)) >> 18) + 128);
                cr[i] = clamp255(((sum_cr[i] + (1 << 17)) >> 18) + 128);
            }
            for (unsigned i = 0; i < 4; i++)
                encode_block(e, y[i], 0, 0);
            encode_block(e, cb, 1, 1);
            encode_block(e, cr, 1, 2);
        }
    if (w->count)
        put_bits(w, 0x7f, 8 - w->count);
    put_word(w, 0xffd9);
    return w->full ? 0 : w->used;
}
