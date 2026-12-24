// SPDX-License-Identifier: GPL-3.0-only
/* A baseline JPEG encoder for cover art: 4:2:0 chroma, the example
 * quantisation and Huffman tables of ITU-T T.81 Annex K, integer arithmetic
 * only. */
#ifndef IAP2_JPEG_H
#define IAP2_JPEG_H

#include <stddef.h>
#include <stdint.h>

/* Encodes a width x height RGB565 picture, rows `row_bytes` apart, each
 * pixel a little-endian 16-bit word, at `quality` 1 to 100. Returns the
 * bytes written to `out`; 0 for a picture larger than `capacity` or a size
 * of 0 or above 65535. */
size_t iap2_jpeg_encode_rgb565(const uint8_t *pixels, size_t row_bytes, unsigned width,
                               unsigned height, unsigned quality, uint8_t *out,
                               size_t capacity, void *scratch);
/* The bytes of the `scratch` block the encoder works in, word-aligned. */
size_t iap2_jpeg_scratch_bytes(void);

#endif /* IAP2_JPEG_H */
