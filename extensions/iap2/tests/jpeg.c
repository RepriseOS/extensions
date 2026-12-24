// SPDX-License-Identifier: GPL-3.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jpeg.h"

/* A picture with gradients, hard edges and noise, as RGB565. */
static void fill(uint8_t *px, unsigned w, unsigned h)
{
    uint32_t seed = 1;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) {
            seed = seed * 1103515245u + 12345u;
            unsigned r = w > 1 ? x * 31 / (w - 1) : 0, g = h > 1 ? y * 63 / (h - 1) : 0;
            unsigned b = ((x / 16 + y / 16) & 1) ? 31 : (seed >> 16) & 7;
            unsigned v = r << 11 | g << 5 | b;
            px[(y * w + x) * 2] = (uint8_t)v;
            px[(y * w + x) * 2 + 1] = (uint8_t)(v >> 8);
        }
}

static size_t find(const uint8_t *j, size_t n, uint8_t marker)
{
    for (size_t i = 0; i + 1 < n; i++)
        if (j[i] == 0xff && j[i + 1] == marker)
            return i;
    return n;
}

static void check(unsigned w, unsigned h)
{
    uint8_t *px = malloc((size_t)w * h * 2);
    uint8_t *out = malloc((size_t)w * h * 2 + 4096);
    void *scratch = malloc(iap2_jpeg_scratch_bytes());
    fill(px, w, h);
    size_t n = iap2_jpeg_encode_rgb565(px, (size_t)w * 2, w, h, 85, out, (size_t)w * h * 2 + 4096,
                                       scratch);
    assert(n > 0);
    assert(out[0] == 0xff && out[1] == 0xd8 && out[n - 2] == 0xff && out[n - 1] == 0xd9);
    size_t sof = find(out, n, 0xc0), sos = find(out, n, 0xda);
    assert(sof < n && sos < n && sof < sos);
    assert((out[sof + 5] << 8 | out[sof + 6]) == (int)h);
    assert((out[sof + 7] << 8 | out[sof + 8]) == (int)w);
    /* In the scan every 0xFF is stuffed with a 0, up to the EOI. */
    for (size_t i = sos + 14; i + 2 < n; i++)
        if (out[i] == 0xff)
            assert(out[i + 1] == 0x00);
    /* Too little room gives 0. */
    assert(iap2_jpeg_encode_rgb565(px, (size_t)w * 2, w, h, 85, out, n - 1, scratch) == 0);
    free(px);
    free(out);
    free(scratch);
}

int main(void)
{
    check(320, 320);
    check(77, 53);
    check(1, 1);
    uint8_t px[2] = {0}, out[16];
    assert(iap2_jpeg_encode_rgb565(px, 2, 0, 1, 85, out, sizeof out, out) == 0);
    puts("iAP2 JPEG encoder tests passed");
    return 0;
}
