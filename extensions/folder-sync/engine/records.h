// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_RECORDS_H
#define FOLDER_RECORDS_H
#include <stddef.h>
#include <stdint.h>

enum { BLOCK_BYTES = 16384 };

struct source {
    void *handle;
    uint32_t size;
    /* Read exactly n bytes. Nonzero on error or cancellation. */
    int (*read)(void *handle, uint32_t offset, void *out, uint32_t n);
};

enum result { COMPLETE, INVALID, IO_ERROR, STOPPED };

/* The nested records of iTunesDB and ArtworkDB, through one window. */
struct cursor {
    struct source file;
    unsigned char *block;
    uint32_t room; /* bytes of block, BLOCK_BYTES at least */
    uint32_t base, available;
    enum result error;
};

struct record {
    uint32_t body, end, kind;
};

static inline uint32_t word(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void put_word(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

/* n bytes at pos, at most a window. Valid until the next call. */
const unsigned char *record_view(struct cursor *, uint32_t pos, uint32_t n, uint32_t limit);
/* The record at a place: its first bytes, or NULL when it is not one. */
const unsigned char *record_open(struct cursor *, uint32_t at, uint32_t limit, const char *tag,
                                 uint32_t minimum, struct record *);
/* Adler-32, from 1. */
uint32_t record_sum(uint32_t sum, const unsigned char *, uint32_t bytes);
#endif
