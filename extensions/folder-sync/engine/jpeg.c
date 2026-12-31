// SPDX-License-Identifier: GPL-3.0-only
/* JPEG after ITU T.81: baseline and progressive, with 8 bits. Each block of
 * 8 x 8 becomes a block of the size the picture is wanted in, from 1 x 1 to
 * 16 x 16, so large covers are never held in full. */
#include "picture.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { PARTS = 4, LOOK = 9, BLOCK_MOST = 16, MATRIX_BITS = 13 };

struct huffman {
    uint16_t look[1 << LOOK]; /* length << 8 | value, 0 for a longer code */
    uint32_t limit[18];       /* the first code after those of a length, at the top of 16 bits */
    int32_t first[17];
    uint8_t values[256];
    uint8_t there;
};

struct part {
    uint8_t id, across, down, quant, dc, ac;
    uint32_t width, height; /* one block in pixels */
    uint32_t line;          /* of the pixels */
    int last;
    unsigned char *pixels;
    /* Only for pictures in several scans. */
    uint32_t blocks_across, blocks_down; /* with those that fill up the last unit */
    uint32_t scan_across, scan_down;     /* without */
    uint32_t keep_across, keep_down;     /* of the 8 x 8 values */
    int16_t *values;
    uint32_t *set; /* two words for a block: which values are not zero */
    int16_t matrix[2][BLOCK_MOST * 8];
};

struct jpeg {
    struct bytes *in;
    const struct heap *heap;
    const struct rows *rows;
    uint32_t bits, held;
    uint32_t missing; /* bytes the data lacks */
    int marker;       /* the marker that ended the data, 0 for none */
    uint32_t width, height, across, down, units_across, units_down;
    uint32_t out_width, out_height, scale;
    uint32_t restart, skip;
    uint32_t count, row;
    int several, progressive, adobe;
    struct part parts[PARTS];
    struct part *scan[PARTS];
    uint32_t scanned, from, to, high, low;
    uint8_t quants_there;
    uint16_t quants[4][64]; /* by row and column */
    struct huffman tables[2][4];
    int16_t block[64];
    uint16_t *places[PARTS]; /* the pixel of a part for each column */
    unsigned char *line;
    unsigned char *memory;
};

static const uint8_t zigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                   12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                   58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* ---- Bits ---- */

static void fill(struct jpeg *j)
{
    while (j->held <= 24) {
        int c = j->marker ? -1 : next_byte(j->in);
        if (c == 0xff) {
            int next;
            do {
                next = next_byte(j->in);
            } while (next == 0xff);
            if (next) {
                j->marker = next < 0 ? 0xd9 : next;
                c = -1;
            }
        }
        if (c < 0) {
            j->marker = j->marker ? j->marker : 0xd9;
            j->missing++;
            c = 0;
        }
        j->bits |= (uint32_t)c << (24 - j->held);
        j->held += 8;
    }
}

/* n: 1 to 16. */
static inline uint32_t take(struct jpeg *j, uint32_t n)
{
    if (j->held < n) {
        fill(j);
    }
    uint32_t v = j->bits >> (32 - n);
    j->bits <<= n;
    j->held -= n;
    return v;
}

static inline int extended(struct jpeg *j, uint32_t n)
{
    if (!n) {
        return 0;
    }
    int v = (int)take(j, n);
    return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

static inline uint32_t decode(struct jpeg *j, const struct huffman *h)
{
    if (j->held < 16) {
        fill(j);
    }
    uint32_t e = h->look[j->bits >> (32 - LOOK)], n = e >> 8;
    if (!n) {
        uint32_t code = j->bits >> 16;
        for (n = LOOK + 1; n <= 16 && code >= h->limit[n]; n++) {
        }
        if (n > 16) {
            j->missing += 1024; /* no such code */
            return 0;
        }
        e = h->values[((int32_t)(code >> (16 - n)) + h->first[n]) & 255];
    }
    j->bits <<= n;
    j->held -= n;
    return e & 255;
}

/* ---- Blocks ---- */

/* cos(pi / 2n) with 30 bits. */
static const int32_t cosines[BLOCK_MOST + 1] = {0,          0,          759250125,  929887697,  992008094,
                                                1021189159, 1037154959, 1046820875, 1053110176, 1057429273,
                                                1060522280, 1062812680, 1064555814, 1065913037, 1066990361,
                                                1067859754, 1068571464};

/* matrix[x * 8 + u]: how much the frequency u gives to the pixel x of n. */
static void make_matrix(int16_t *matrix, uint32_t n)
{
    int32_t cosine[4 * BLOCK_MOST];
    cosine[0] = 1 << 30;
    cosine[1] = cosines[n];
    for (uint32_t i = 2; i < 4 * n; i++) {
        cosine[i] = (int32_t)(((int64_t)cosine[1] * cosine[i - 1] >> 29) - cosine[i - 2]);
    }
    for (uint32_t x = 0; x < n; x++) {
        for (uint32_t u = 0; u < 8; u++) {
            int32_t v = u ? cosine[(2 * x + 1) * u % (4 * n)] : cosines[2];
            matrix[x * 8 + u] = u < n ? (int16_t)((v + (1 << (30 - MATRIX_BITS))) >> (31 - MATRIX_BITS)) : 0;
        }
    }
}

static inline unsigned char pixel(int32_t v)
{
    return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* columns, rows: how many of the values can be other than zero. */
static void transform(const struct part *p, const int16_t *block, uint32_t columns, uint32_t rows,
                      unsigned char *out)
{
    enum { FIRST = 10, SECOND = 2 * MATRIX_BITS - FIRST };

    int32_t middle[8 * BLOCK_MOST];
    if (columns == 1 && rows == 1) {
        unsigned char v = pixel(((block[0] + 4) >> 3) + 128);
        for (uint32_t y = 0; y < p->height; y++) {
            memset(out + y * p->line, v, p->width);
        }
        return;
    }
    for (uint32_t u = 0; u < columns; u++) {
        const int16_t *m = p->matrix[1];
        for (uint32_t y = 0; y < p->height; y++, m += 8) {
            int32_t sum = 1 << (FIRST - 1);
            for (uint32_t v = 0; v < rows; v++) {
                sum += block[v * 8 + u] * m[v];
            }
            middle[y * 8 + u] = sum >> FIRST;
        }
    }
    for (uint32_t y = 0; y < p->height; y++, out += p->line) {
        const int16_t *m = p->matrix[0];
        const int32_t *from = middle + y * 8;
        for (uint32_t x = 0; x < p->width; x++, m += 8) {
            int32_t sum = (128 << SECOND) + (1 << (SECOND - 1));
            for (uint32_t u = 0; u < columns; u++) {
                sum += from[u] * m[u];
            }
            out[x] = pixel(sum >> SECOND);
        }
    }
}

static inline int16_t limited(int32_t v)
{
    return (int16_t)(v > 2047 ? 2047 : v < -2048 ? -2048 : v);
}

static void read_block(struct jpeg *j, struct part *p, unsigned char *out)
{
    const struct huffman *ac = &j->tables[1][p->ac];
    const uint16_t *quant = j->quants[p->quant];
    uint32_t columns = 1, rows = 1, keep_across = p->keep_across, keep_down = p->keep_down;
    p->last += extended(j, decode(j, &j->tables[0][p->dc]) & 15);
    j->block[0] = limited(p->last * quant[0]);
    for (uint32_t k = 1; k < 64; k++) {
        uint32_t e = decode(j, ac), n = e & 15;
        k += e >> 4;
        if (!n) {
            if (e != 0xf0) {
                break;
            }
            continue;
        }
        int v = extended(j, n);
        uint32_t at = zigzag[k & 63], u = at & 7, down = at >> 3;
        if (u < keep_across && down < keep_down) {
            j->block[at] = limited(v * quant[at]);
            columns = u >= columns ? u + 1 : columns;
            rows = down >= rows ? down + 1 : rows;
        }
    }
    transform(p, j->block, columns, rows, out);
    for (uint32_t y = 0; y < rows; y++) {
        memset(j->block + 8 * y, 0, 8 * sizeof *j->block);
    }
}

/* ---- Rows ---- */

static void colors(struct jpeg *j, uint32_t y)
{
    const unsigned char *in[PARTS];
    unsigned char *out = j->line;
    for (uint32_t i = 0; i < j->count; i++) {
        const struct part *p = &j->parts[i];
        uint32_t row = y * (p->down * p->height) / (j->down * j->scale);
        in[i] = p->pixels + row * p->line;
    }
    if (j->count == 1) {
        for (uint32_t x = 0; x < j->out_width; x++, out += 3) {
            out[0] = out[1] = out[2] = in[0][x];
        }
        return;
    }
    for (uint32_t x = 0; x < j->out_width; x++, out += 3) {
        int a = in[0][j->places[0][x]], b = in[1][j->places[1][x]], c = in[2][j->places[2][x]];
        if (j->adobe != 0) {
            int cb = b - 128, cr = c - 128, luma = (a << 16) + (1 << 15);
            a = pixel((luma + 91881 * cr) >> 16);
            b = pixel((luma - 22554 * cb - 46802 * cr) >> 16);
            c = pixel((luma + 116130 * cb) >> 16);
            if (j->count == 4) {
                a = 255 - a;
                b = 255 - b;
                c = 255 - c;
            }
        }
        if (j->count == 4) {
            /* The inks of CMYK, stored as what they leave of the light. */
            int k = in[3][j->places[3][x]];
            a = a * k / 255;
            b = b * k / 255;
            c = c * k / 255;
        }
        out[0] = (unsigned char)a;
        out[1] = (unsigned char)b;
        out[2] = (unsigned char)c;
    }
}

static void give_rows(struct jpeg *j)
{
    uint32_t n = j->down * j->scale;
    for (uint32_t y = 0; y < n && j->row < j->out_height; y++, j->row++) {
        colors(j, y);
        j->rows->row(j->rows->handle, j->line);
    }
}

/* ---- Scans ---- */

/* Whether the data can be used so far. Zeros stand in for what it lacks, and
 * those that are still held did no harm. */
static int sound(const struct jpeg *j)
{
    return j->missing * 8 <= j->held + 64 && !j->in->failed;
}

/* After a restart interval. Nonzero when the data ended. */
static int restart(struct jpeg *j)
{
    if (!sound(j)) {
        return 1;
    }
    if (!j->marker) {
        /* Bits that fill the last byte, then the marker. */
        j->bits = j->held = 0;
        int c;
        do {
            c = next_byte(j->in);
        } while (c >= 0 && c != 0xff);
        while (c == 0xff) {
            c = next_byte(j->in);
        }
        j->marker = c < 0 ? 0xd9 : c;
    }
    if (j->marker < 0xd0 || j->marker > 0xd7) {
        return 1;
    }
    j->marker = 0;
    j->bits = j->held = j->skip = j->missing = 0;
    for (uint32_t i = 0; i < j->count; i++) {
        j->parts[i].last = 0;
    }
    return 0;
}

static void first_values(struct jpeg *j, struct part *p, int16_t *values, uint32_t *set)
{
    if (!j->from) {
        p->last += extended(j, decode(j, &j->tables[0][p->dc]) & 15);
        values[0] = limited(p->last * (1 << j->low));
        if (j->progressive) {
            return;
        }
    }
    if (j->skip) {
        j->skip--;
        return;
    }
    const struct huffman *ac = &j->tables[1][p->ac];
    for (uint32_t k = j->from ? j->from : 1; k <= j->to; k++) {
        uint32_t e = decode(j, ac), n = e & 15, zeros = e >> 4;
        if (!n && zeros < 15) {
            j->skip = zeros ? (1u << zeros) + take(j, zeros) - 1 : 0;
            return;
        }
        k += zeros;
        if (n) {
            int v = extended(j, n);
            uint32_t at = zigzag[k & 63], u = at & 7, down = at >> 3;
            set[at >> 5] |= 1u << (at & 31);
            if (u < p->keep_across && down < p->keep_down) {
                values[down * p->keep_across + u] = limited(v * (1 << j->low));
            }
        }
    }
}

static void refine(struct jpeg *j, const struct part *p, int16_t *values, uint32_t at)
{
    if (!take(j, 1)) {
        return;
    }
    uint32_t u = at & 7, down = at >> 3;
    if (u < p->keep_across && down < p->keep_down) {
        int16_t *v = values + down * p->keep_across + u;
        *v = limited(*v + (*v < 0 ? -(1 << j->low) : 1 << j->low));
    }
}

static void more_values(struct jpeg *j, struct part *p, int16_t *values, uint32_t *set)
{
    if (!j->from) {
        values[0] = (int16_t)(values[0] | (int)(take(j, 1) << j->low));
        return;
    }
    uint32_t k = j->from;
    while (k <= j->to && !j->skip) {
        uint32_t e = decode(j, &j->tables[1][p->ac]), zeros = e >> 4;
        int v = 0;
        if (e & 15) {
            v = take(j, 1) ? 1 << j->low : -(1 << j->low);
        } else if (zeros < 15) {
            j->skip = (1u << zeros) + (zeros ? take(j, zeros) : 0);
            break;
        }
        for (; k <= j->to; k++) {
            uint32_t at = zigzag[k], bit = 1u << (at & 31);
            if (set[at >> 5] & bit) {
                refine(j, p, values, at);
            } else if (zeros) {
                zeros--;
            } else {
                uint32_t u = at & 7, down = at >> 3;
                if (v) {
                    set[at >> 5] |= bit;
                }
                if (v && u < p->keep_across && down < p->keep_down) {
                    values[down * p->keep_across + u] = (int16_t)v;
                }
                k++;
                break;
            }
        }
    }
    if (j->skip) {
        for (; k <= j->to; k++) {
            uint32_t at = zigzag[k];
            if (set[at >> 5] >> (at & 31) & 1) {
                refine(j, p, values, at);
            }
        }
        j->skip--;
    }
}

static void keep_block(struct jpeg *j, struct part *p, uint32_t x, uint32_t y)
{
    uint32_t i = y * p->blocks_across + x;
    int16_t *values = p->values + i * p->keep_across * p->keep_down;
    if (j->high) {
        more_values(j, p, values, p->set + 2 * i);
    } else {
        first_values(j, p, values, p->set + 2 * i);
    }
}

static enum picture_result read_scan(struct jpeg *j)
{
    uint32_t across = j->units_across, down = j->units_down, left = j->restart;
    struct part *one = j->scanned == 1 ? j->scan[0] : NULL;
    j->bits = j->held = j->skip = j->missing = 0;
    j->marker = 0;
    for (uint32_t i = 0; i < j->count; i++) {
        j->parts[i].last = 0;
    }
    if (one && j->several) {
        across = one->scan_across;
        down = one->scan_down;
    } else if (one) {
        /* One part of any sampling: its blocks come one by one. */
        one->across = one->down = 1;
    }
    for (uint32_t y = 0; y < down; y++) {
        for (uint32_t x = 0; x < across; x++) {
            if (j->restart && !left--) {
                if (restart(j)) {
                    return PICTURE_BAD;
                }
                left = j->restart - 1;
            }
            if (one && j->several) {
                keep_block(j, one, x, y);
                continue;
            }
            for (uint32_t i = 0; i < j->scanned; i++) {
                struct part *p = j->scan[i];
                for (uint32_t b = 0; b < (uint32_t)p->across * p->down; b++) {
                    uint32_t bx = x * p->across + b % p->across, by = b / p->across;
                    if (j->several) {
                        keep_block(j, p, bx, y * p->down + by);
                    } else {
                        read_block(j, p, p->pixels + by * p->height * p->line + bx * p->width);
                    }
                }
            }
        }
        if (!sound(j)) {
            return PICTURE_BAD;
        }
        if (!j->several) {
            give_rows(j);
        }
    }
    return PICTURE_OK;
}

static void give_kept(struct jpeg *j)
{
    for (uint32_t y = 0; y < j->units_down; y++) {
        for (uint32_t i = 0; i < j->count; i++) {
            struct part *p = &j->parts[i];
            const uint16_t *quant = j->quants[p->quant];
            for (uint32_t b = 0; b < p->down * p->blocks_across; b++) {
                uint32_t row = b / p->blocks_across, x = b % p->blocks_across, columns = 1, rows = 1;
                const int16_t *v =
                    p->values + ((y * p->down + row) * p->blocks_across + x) * p->keep_across * p->keep_down;
                for (uint32_t at = 0; at < p->keep_down; at++) {
                    for (uint32_t u = 0; u < p->keep_across; u++, v++) {
                        j->block[at * 8 + u] = *v ? limited(*v * quant[at * 8 + u]) : 0;
                        if (*v) {
                            columns = u >= columns ? u + 1 : columns;
                            rows = at + 1;
                        }
                    }
                }
                transform(p, j->block, columns, rows, p->pixels + row * p->height * p->line + x * p->width);
            }
        }
        give_rows(j);
    }
}

/* ---- Segments ---- */

struct segment {
    struct jpeg *j;
    uint32_t left;
    int short_of;
};

static uint32_t get8(struct segment *s)
{
    int c = s->left ? next_byte(s->j->in) : -1;
    if (c < 0) {
        s->short_of = 1;
        return 0;
    }
    s->left--;
    return (uint32_t)c;
}

static uint32_t get16(struct segment *s)
{
    uint32_t high = get8(s);
    return high << 8 | get8(s);
}

static void read_quants(struct segment *s)
{
    while (s->left && !s->short_of) {
        uint32_t kind = get8(s), n = kind & 3;
        for (int i = 0; i < 64; i++) {
            s->j->quants[n][zigzag[i]] = (uint16_t)(kind >> 4 ? get16(s) : get8(s));
        }
        s->j->quants_there |= (uint8_t)(1 << n);
    }
}

static void read_huffman(struct segment *s)
{
    while (s->left && !s->short_of) {
        uint32_t kind = get8(s), code = 0, at = 0, total = 0;
        struct huffman *h = &s->j->tables[kind >> 4 & 1][kind & 3];
        uint8_t lengths[17];
        for (int n = 1; n <= 16; n++) {
            lengths[n] = (uint8_t)get8(s);
            total += lengths[n];
        }
        if (total > 256) {
            s->short_of = 1;
            return;
        }
        for (uint32_t i = 0; i < total; i++) {
            h->values[i] = (uint8_t)get8(s);
        }
        memset(h->look, 0, sizeof h->look);
        for (uint32_t n = 1; n <= 16; n++) {
            h->first[n] = (int32_t)at - (int32_t)code;
            if (code + lengths[n] > 1u << n) {
                s->short_of = 1;
                return;
            }
            for (uint32_t i = 0; i < lengths[n]; i++, code++, at++) {
                for (uint32_t k = 0; n <= LOOK && k < 1u << (LOOK - n); k++) {
                    h->look[(code << (LOOK - n)) + k] = (uint16_t)(n << 8 | h->values[at]);
                }
            }
            h->limit[n] = code << (16 - n);
            code <<= 1;
        }
        h->there = 1;
    }
}

static uint32_t rounded(uint32_t a, uint32_t b)
{
    return (a + b - 1) / b;
}

static enum picture_result read_frame(struct segment *s, int kind)
{
    struct jpeg *j = s->j;
    j->progressive = kind == 0xc2;
    if (get8(s) != 8 || j->count) {
        return PICTURE_BAD;
    }
    j->height = get16(s);
    j->width = get16(s);
    j->count = get8(s);
    if (!j->width || !j->height || j->width > PICTURE_SIDE_MOST || j->height > PICTURE_SIDE_MOST ||
        (j->count != 1 && j->count != 3 && j->count != 4)) {
        return PICTURE_BAD;
    }
    for (uint32_t i = 0; i < j->count; i++) {
        struct part *p = &j->parts[i];
        p->id = (uint8_t)get8(s);
        uint32_t sampling = get8(s);
        p->across = sampling >> 4;
        p->down = sampling & 15;
        p->quant = get8(s) & 3;
        if (!p->across || p->across > 4 || !p->down || p->down > 4) {
            return PICTURE_BAD;
        }
        j->across = p->across > j->across ? p->across : j->across;
        j->down = p->down > j->down ? p->down : j->down;
    }
    return s->short_of ? PICTURE_BAD : PICTURE_OK;
}

/* A part with fewer samples gets larger blocks instead of repeated pixels. */
static uint32_t block_size(uint32_t scale, uint32_t most, uint32_t own)
{
    uint32_t n = scale * most / own;
    return n * own == scale * most && n <= 8 ? n : scale;
}

static enum picture_result prepare(struct jpeg *j)
{
    uint32_t longest = j->width > j->height ? j->width : j->height, bytes = 0, line = 0;
    j->scale = rounded(j->rows->side * 8, longest);
    j->scale = j->scale > BLOCK_MOST ? BLOCK_MOST : j->scale;
    if (j->count == 1) {
        j->across = j->down = 1;
        j->parts[0].across = j->parts[0].down = 1;
    }
    j->out_width = rounded(j->width * j->scale, 8);
    j->out_height = rounded(j->height * j->scale, 8);
    j->units_across = rounded(j->width, 8 * j->across);
    j->units_down = rounded(j->height, 8 * j->down);
    for (uint32_t i = 0; i < j->count; i++) {
        struct part *p = &j->parts[i];
        p->width = block_size(j->scale, j->across, p->across);
        p->height = block_size(j->scale, j->down, p->down);
        if (j->several) {
            p->width = p->height = j->scale; /* fewer values to keep */
        }
        p->keep_across = p->width < 8 ? p->width : 8;
        p->keep_down = p->height < 8 ? p->height : 8;
        p->blocks_across = j->units_across * p->across;
        p->blocks_down = j->units_down * p->down;
        p->scan_across = rounded(rounded(j->width * p->across, j->across), 8);
        p->scan_down = rounded(rounded(j->height * p->down, j->down), 8);
        p->line = p->blocks_across * p->width;
        make_matrix(p->matrix[0], p->width);
        make_matrix(p->matrix[1], p->height);
        line += p->line * p->down * p->height;
        if (j->several) {
            uint32_t blocks = p->blocks_across * p->blocks_down;
            bytes += blocks * (8 + 2 * p->keep_across * p->keep_down);
        }
    }
    uint32_t columns = j->out_width * 2 * j->count;
    bytes += columns + line + j->out_width * 3 + 32;
    if (bytes > PICTURE_BYTES_MOST) {
        return PICTURE_BAD;
    }
    j->memory = j->heap->alloc(j->heap->handle, bytes);
    if (!j->memory) {
        return PICTURE_MEMORY;
    }
    memset(j->memory, 0, bytes);
    /* From words down to bytes, so that each lies on its own size. */
    unsigned char *at = j->memory;
    for (uint32_t i = 0; i < j->count && j->several; i++) {
        struct part *p = &j->parts[i];
        p->set = (uint32_t *)at;
        at += p->blocks_across * p->blocks_down * 8;
    }
    for (uint32_t i = 0; i < j->count && j->several; i++) {
        struct part *p = &j->parts[i];
        p->values = (int16_t *)at;
        at += p->blocks_across * p->blocks_down * p->keep_across * p->keep_down * 2;
    }
    for (uint32_t i = 0; i < j->count; i++) {
        struct part *p = &j->parts[i];
        j->places[i] = (uint16_t *)at;
        at += j->out_width * 2;
        for (uint32_t x = 0; x < j->out_width; x++) {
            j->places[i][x] = (uint16_t)(x * (p->across * p->width) / (j->across * j->scale));
        }
    }
    for (uint32_t i = 0; i < j->count; i++) {
        struct part *p = &j->parts[i];
        p->pixels = at;
        at += p->line * p->down * p->height;
    }
    j->line = at;
    return j->rows->size(j->rows->handle, j->out_width, j->out_height) ? PICTURE_BAD : PICTURE_OK;
}

static enum picture_result open_scan(struct segment *s)
{
    struct jpeg *j = s->j;
    uint32_t units = 0;
    j->scanned = get8(s);
    if (!j->count || !j->scanned || j->scanned > j->count) {
        return PICTURE_BAD;
    }
    for (uint32_t i = 0; i < j->scanned; i++) {
        uint32_t id = get8(s), tables = get8(s), n = 0;
        while (n < j->count && j->parts[n].id != id) {
            n++;
        }
        if (n == j->count) {
            return PICTURE_BAD;
        }
        j->scan[i] = &j->parts[n];
        j->parts[n].dc = tables >> 4 & 3;
        j->parts[n].ac = tables & 3;
        units += j->parts[n].across * j->parts[n].down;
    }
    j->from = get8(s);
    j->to = get8(s);
    uint32_t steps = get8(s);
    j->high = steps >> 4;
    j->low = steps & 15;
    if (!j->progressive) {
        j->from = j->high = j->low = 0;
        j->to = 63;
    }
    if (s->short_of || j->from > j->to || j->to > 63 || j->low > 13 || (j->scanned > 1 && units > 10) ||
        (j->progressive && j->from && j->scanned > 1)) {
        return PICTURE_BAD;
    }
    for (uint32_t i = 0; i < j->scanned; i++) {
        const struct part *p = j->scan[i];
        int dc = !j->from && !j->high, ac = j->to && (j->from || !j->progressive);
        if ((dc && !j->tables[0][p->dc].there) || (ac && !j->tables[1][p->ac].there)) {
            return PICTURE_BAD;
        }
    }
    if (!j->memory) {
        j->several = j->progressive || j->scanned < j->count;
        return prepare(j);
    }
    return j->several ? PICTURE_OK : PICTURE_BAD;
}

/* The next marker, -1 at the end. */
static int next_marker(struct jpeg *j)
{
    int c = j->marker;
    j->marker = 0;
    while (c <= 0) {
        do {
            c = next_byte(j->in);
        } while (c >= 0 && c != 0xff);
        while (c == 0xff) {
            c = next_byte(j->in);
        }
        if (c < 0) {
            return -1;
        }
    }
    return c;
}

static enum picture_result read_all(struct jpeg *j)
{
    uint32_t scans = 0;
    if (next_byte(j->in) != 0xff || next_byte(j->in) != 0xd8) {
        return PICTURE_BAD;
    }
    for (int marker; (marker = next_marker(j)) != 0xd9;) {
        enum picture_result r = PICTURE_OK;
        if (marker < 0) {
            break;
        }
        if (marker >= 0xd0 && marker <= 0xd8) {
            continue;
        }
        struct segment s = {j, 2, 0};
        uint32_t length = get16(&s);
        if (s.short_of || length < 2) {
            return PICTURE_BAD;
        }
        s.left = length - 2;
        if (marker == 0xdb) {
            read_quants(&s);
        } else if (marker == 0xc4) {
            read_huffman(&s);
        } else if (marker == 0xdd) {
            j->restart = get16(&s);
        } else if (marker >= 0xc0 && marker <= 0xc2) {
            r = read_frame(&s, marker);
        } else if ((marker >= 0xc3 && marker <= 0xcf) || marker == 0xde) {
            return PICTURE_BAD;
        } else if (marker == 0xee && s.left >= 12) {
            static const char name[] = "Adobe";
            int same = 1;
            for (int i = 0; i < 5; i++) {
                same &= get8(&s) == (unsigned char)name[i];
            }
            for (int i = 0; i < 6; i++) {
                get8(&s);
            }
            j->adobe = same ? (int)get8(&s) : j->adobe;
        } else if (marker == 0xda) {
            r = open_scan(&s);
        }
        if (r != PICTURE_OK || s.short_of) {
            return r != PICTURE_OK ? r : PICTURE_BAD;
        }
        while (s.left && !s.short_of) {
            uint32_t n = (uint32_t)(j->in->end - j->in->at);
            n = n < s.left ? n : s.left;
            j->in->at += n;
            s.left -= n;
            if (s.left) {
                get8(&s);
            }
        }
        if (marker == 0xda) {
            r = read_scan(j);
            if (r != PICTURE_OK) {
                return r;
            }
            scans++;
            if (!j->several) {
                return PICTURE_OK;
            }
        }
    }
    if (!scans || j->in->failed) {
        return PICTURE_BAD;
    }
    give_kept(j);
    return PICTURE_OK;
}

enum picture_result jpeg_read(struct bytes *in, const struct heap *heap, const struct rows *rows)
{
    struct jpeg *j = heap->alloc(heap->handle, sizeof *j);
    if (!j) {
        return PICTURE_MEMORY;
    }
    memset(j, 0, sizeof *j);
    j->in = in;
    j->heap = heap;
    j->rows = rows;
    j->adobe = -1;
    enum picture_result r = read_all(j);
    if (j->memory) {
        heap->release(heap->handle, j->memory);
    }
    heap->release(heap->handle, j);
    return r;
}
