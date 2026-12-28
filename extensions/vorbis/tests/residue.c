/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "codebook.h"

void *ogg_malloc(size_t n) { return malloc(n); }
void *ogg_calloc(size_t n, size_t size) { return calloc(n, size); }
void ogg_free(void *ptr) { free(ptr); }

static void check(int dim, int shift, int entries, int channels)
{
    /* The sparse, unordered book has codes 00, 1, 010, 0110, ... 0111111111.
       This exercises both the direct table and the long-code search. */
    long lengths[] = {2, 0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 10};
    static_codebook src = {.entries = 12, .dim = dim, .lengthlist = lengths};
    codebook book;
    assert(vorbis_book_init_decode(&book, &src) == 0);
    book.valuelist = calloc(11 * dim, sizeof(*book.valuelist));
    for (int i = 0; i < 11; i++)
        for (int j = 0; j < dim; j++)
            book.valuelist[i * dim + j] = 100 * book.dec_index[i] + j;

    _Alignas(4) unsigned char packed[128] = {0};
    int bits = 0;
    int32_t left[524] = {0}, right[524] = {0};
    int32_t *planes[] = {left, right};
    int32_t expected[2][524] = {{0}};
    for (int i = 0; i < entries; i++) {
        int symbol = i % 11;
        int index = symbol ? symbol + 1 : 0;
        int length = lengths[index];
        unsigned code = symbol == 1 ? 1 : (1u << (length - (symbol != 10))) - 2;
        for (int j = 0; j < length; j++, bits++)
            packed[bits / 8] |= ((code >> j) & 1) << (bits % 8);
        for (int j = 0; j < dim; j++) {
            int value = 100 * index + j;
            int offset = i * dim + j;
            expected[offset % channels][3 + offset / channels] =
                shift < 0 ? value << -shift : value >> shift;
        }
    }

    oggpack_buffer b;
    int bytes = (bits + 7) / 8;
    int frames = entries * dim / channels;
    oggpack_readinit(&b, packed, bytes);
    assert(vorbis_book_decodevv_add(&book, planes, 3, channels, &b, frames, shift) == 0);
    assert(b.endbyte * 8 + b.endbit == bits);
    assert(!memcmp(expected[0], left, sizeof(left)));
    assert(!memcmp(expected[1], right, sizeof(right)));
    oggpack_readinit(&b, packed, bytes - 1);
    assert(vorbis_book_decodevv_add(&book, planes, 3, channels, &b, frames, shift) == -1);
    vorbis_book_clear(&book);
}

static void check_long_codes(void)
{
    long lengths[33];
    for (int i = 0; i < 32; i++)
        lengths[i] = i + 1;
    lengths[32] = 32;
    static_codebook src = {.entries = 33, .dim = 1, .lengthlist = lengths};
    codebook book;
    assert(vorbis_book_init_decode(&book, &src) == 0);
    for (int i = 0; i < 32; i++)
        assert(book.codelist[i] == ~(UINT32_MAX >> i));
    assert(book.codelist[32] == UINT32_MAX);
    vorbis_book_clear(&book);
}

int main(void)
{
    check_long_codes();
    for (int dim = 1; dim <= 8; dim *= 2)
        for (int shift = -2; shift <= 2; shift += 2)
            for (int entries = 31; entries <= 65; entries++) {
                check(dim, shift, entries, 1);
                if ((entries * dim) % 2 == 0)
                    check(dim, shift, entries, 2);
            }
}
