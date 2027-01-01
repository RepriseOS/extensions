// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_PICTURE_H
#define FOLDER_PICTURE_H
#include <stdint.h>

/* Pictures of any size, as the few small ones the iPod shows. */

/* The bytes of a picture, a piece at a time. */
struct bytes {
    const unsigned char *at, *end;
    int (*more)(struct bytes *); /* the next piece, 0 at the end */
    void *handle;
    int failed; /* a read failed */
};

struct heap {
    void *handle;
    void *(*alloc)(void *, uint32_t bytes);
    void (*release)(void *, void *);
};

/* Takes the rows of a picture, RGB, one after another. */
struct rows {
    void *handle;
    /* Before the first row. Nonzero ends the picture. */
    int (*size)(void *, uint32_t width, uint32_t height);
    void (*row)(void *, const unsigned char *rgb);
    uint32_t side; /* the rows need not have more pixels than this on the long side */
};

enum picture_result {
    PICTURE_OK,
    PICTURE_BAD,    /* damaged, of another kind, or too large in several scans */
    PICTURE_MEMORY, /* not enough right now */
};

enum { PICTURE_SIDE_MOST = 16384, PICTURE_BYTES_MOST = 6 << 20 };

enum picture_result jpeg_read(struct bytes *, const struct heap *, const struct rows *);
enum picture_result png_read(struct bytes *, const struct heap *, const struct rows *);

/* Scales rows by the average of what each pixel covers. The result lies in the
 * middle of width x height pixels, with black around it. */
struct scale {
    uint32_t from_width, from_height;
    uint32_t to_width, to_height; /* without the black */
    uint32_t width, height, left, top;
    uint32_t left_over, done; /* of the row that is being made */
    uint32_t inverse;
    uint32_t *sums;
    unsigned char *line, *out;
    void *handle;
    void (*row)(void *, uint32_t y, const unsigned char *rgb);
};

/* memory: for scale_bytes(width), aligned to 4. fill: 1 stretches it. */
uint32_t scale_bytes(uint32_t width);
void scale_begin(struct scale *, void *memory, uint32_t from_width, uint32_t from_height, uint32_t width,
                 uint32_t height, int fill);
void scale_row(struct scale *, const unsigned char *rgb);

static inline int next_byte(struct bytes *b)
{
    return b->at < b->end || b->more(b) ? *b->at++ : -1;
}
#endif
