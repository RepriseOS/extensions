// SPDX-License-Identifier: GPL-3.0-only
/* test_picture FILE SIDE OUT.ppm: a picture scaled into a square.
 * test_picture FILE SIDE: damaged copies of the file, to find bad reads. */
#include "osos-2.0.5.h"
#include "picture.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

int Zlib_InflateInit(struct z_stream_s *z, const char *version, int bytes)
{
    assert(bytes == sizeof(z_stream));
    return inflateInit_((z_streamp)z, version, bytes);
}

int Zlib_Inflate(struct z_stream_s *z, int flush)
{
    return inflate((z_streamp)z, flush);
}

int Zlib_InflateEnd(struct z_stream_s *z)
{
    return inflateEnd((z_streamp)z);
}

static uint32_t memory, peak, side;
static unsigned char *data, *copy, *out;
static size_t size, given;

static void *get(void *handle, uint32_t bytes)
{
    (void)handle;
    uint32_t *p = bytes < 32u << 20 ? malloc(bytes + 16) : NULL;
    if (!p) {
        return NULL;
    }
    p[0] = bytes;
    memory += bytes;
    peak = memory > peak ? memory : peak;
    memset(p + 4, 0xa5, bytes);
    return p + 4;
}

static void release(void *handle, void *p)
{
    (void)handle;
    memory -= ((uint32_t *)p - 4)[0];
    free((uint32_t *)p - 4);
}

/* Pieces of an odd size, each in its own memory. */
static int more(struct bytes *b)
{
    free(copy);
    copy = NULL;
    size_t n = size - given < 977 ? size - given : 977;
    if (!n) {
        b->at = b->end = NULL;
        return 0;
    }
    copy = malloc(n);
    memcpy(copy, data + given, n);
    given += n;
    b->at = copy;
    b->end = copy + n;
    return 1;
}

static struct scale scale;
static void *scale_memory;
static uint32_t width, height, rows_seen;

static void put(void *handle, uint32_t y, const unsigned char *rgb)
{
    (void)handle;
    assert(y < side);
    memcpy(out + y * side * 3, rgb, side * 3);
}

static int sized(void *handle, uint32_t w, uint32_t h)
{
    (void)handle;
    width = w;
    height = h;
    scale_memory = malloc(scale_bytes(side));
    scale_begin(&scale, scale_memory, w, h, side, side, 0);
    scale.row = put;
    return 0;
}

static void row(void *handle, const unsigned char *rgb)
{
    (void)handle;
    rows_seen++;
    assert(rows_seen <= height);
    scale_row(&scale, rgb);
}

static enum picture_result once(void)
{
    struct bytes in = {.more = more};
    struct heap heap = {NULL, get, release};
    struct rows rows = {NULL, sized, row, side};
    given = rows_seen = 0;
    scale_memory = NULL;
    memset(out, 0, side * side * 3);
    enum picture_result r =
        size && data[0] == 0x89 ? png_read(&in, &heap, &rows) : jpeg_read(&in, &heap, &rows);
    assert(!memory && (r != PICTURE_OK || (rows_seen == height && scale.done == scale.to_height)));
    free(scale_memory);
    free(copy);
    copy = NULL;
    return r;
}

int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb");
    assert(argc > 2 && f);
    side = (uint32_t)atoi(argv[2]);
    data = malloc(64 << 20);
    size = fread(data, 1, 64 << 20, f);
    fclose(f);
    out = malloc(side * side * 3);
    if (argc > 3) {
        enum picture_result r = once();
        f = fopen(argv[3], "wb");
        fprintf(f, "P6 %u %u 255\n", side, side);
        fwrite(out, 1, side * side * 3, f);
        fclose(f);
        printf("%d %u %u %u\n", r, width, height, peak);
        return 0;
    }
    unsigned char *whole = malloc(size);
    size_t full = size;
    memcpy(whole, data, size);
    srand(7);
    int read = 0;
    for (int i = 0; i < 300; i++) {
        size = i % 3 ? full : (size_t)rand() % full;
        memcpy(data, whole, full);
        for (int n = rand() % 5 + (i % 3 != 0); n; n--) {
            data[(size_t)rand() % (i % 2 ? full : full < 700 ? full : 700)] = (unsigned char)rand();
        }
        read += once() == PICTURE_OK;
    }
    printf("%d\n", read);
    free(whole);
    free(data);
    free(out);
}
