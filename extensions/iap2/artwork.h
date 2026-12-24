// SPDX-License-Identifier: GPL-3.0-only
/*
 * From RevisionOS Car Audio by 0xAu (aurelian-th/ipod-things e2ced6c).
 * Modified by the RepriseOS authors, 2026: the image buffer comes from the
 * reader at the picture's size.
 */
#ifndef IAP2_ARTWORK_H
#define IAP2_ARTWORK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IAP2_ARTWORK_MAX_BYTES 524288U

struct iap2_art_reader {
    void *context;
    bool (*read)(void *context, void *buf, size_t len, size_t *out_read);
    bool (*seek)(void *context, uint64_t offset);
    /* A buffer of `len` bytes for a picture found in the file, or NULL to
     * skip it. A later call may replace the buffer of an earlier one. */
    uint8_t *(*buffer)(void *context, size_t len);
};

/* The first embedded JPEG of an MP4, ID3 or FLAC file, up to `max_len`
 * bytes, in the reader's buffer; its length in *out_len. */
bool iap2_artwork_extract_jpeg(const struct iap2_art_reader *reader,
                               size_t max_len,
                               uint8_t **out_buf,
                               size_t *out_len);

#endif /* IAP2_ARTWORK_H */

