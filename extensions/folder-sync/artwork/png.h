/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED
#define FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED

#include "osos-2.0.5.h"
#include <stddef.h>
#include <stdint.h>

#if defined(__arm__)
/* The stream of the firmware's zlib 1.2.3. */
struct z_stream_s {
    const uint8_t *next_in;
    uint32_t avail_in, total_in;
    uint8_t *next_out;
    uint32_t avail_out, total_out;
    const char *msg;
    void *state;
    void *(*zalloc)(void *opaque, unsigned items, unsigned size);
    void (*zfree)(void *opaque, void *memory);
    void *opaque;
    int data_type;
    uint32_t adler, reserved;
};
_Static_assert(offsetof(struct z_stream_s, next_in) == z_stream_next_in, "next_in");
_Static_assert(offsetof(struct z_stream_s, avail_in) == z_stream_avail_in, "avail_in");
_Static_assert(offsetof(struct z_stream_s, total_in) == z_stream_total_in, "total_in");
_Static_assert(offsetof(struct z_stream_s, next_out) == z_stream_next_out, "next_out");
_Static_assert(offsetof(struct z_stream_s, avail_out) == z_stream_avail_out, "avail_out");
_Static_assert(offsetof(struct z_stream_s, total_out) == z_stream_total_out, "total_out");
_Static_assert(offsetof(struct z_stream_s, msg) == z_stream_msg, "msg");
_Static_assert(offsetof(struct z_stream_s, state) == z_stream_state, "state");
_Static_assert(offsetof(struct z_stream_s, zalloc) == z_stream_zalloc, "zalloc");
_Static_assert(offsetof(struct z_stream_s, zfree) == z_stream_zfree, "zfree");
_Static_assert(offsetof(struct z_stream_s, opaque) == z_stream_opaque, "opaque");
_Static_assert(offsetof(struct z_stream_s, data_type) == z_stream_data_type, "data_type");
_Static_assert(offsetof(struct z_stream_s, adler) == z_stream_adler, "adler");
_Static_assert(sizeof(struct z_stream_s) == 0x38, "Zlib_InflateInit checks the size");
#define INFLATE_BYTES (0x2530 + 32768) /* what Zlib_InflateInit and Zlib_Inflate allocate */
#else
/* The host tests use the computer's zlib. Its state is larger. */
#include <zlib.h>
#define Zlib_InflateInit(stream, version, bytes) inflateInit_(stream, ZLIB_VERSION, sizeof(z_stream))
#define Zlib_Inflate inflate
#define INFLATE_BYTES (0x4000 + 32768 + 64)
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct png {
    struct z_stream_s stream;
    unsigned taken; /* Bytes of heap in use */
    unsigned bpp;
    unsigned color;
    unsigned used;
    unsigned row;
    unsigned colors;
    uint8_t palette[256][3];
    uint8_t alpha[256];
    uint64_t heap[INFLATE_BYTES / 8]; /* The decoder's state and window */
    uint8_t raw[2][4 * MAX_SIDE + 1]; /* Filtered rows */
    uint8_t rgb[2][3 * MAX_SIDE];     /* Decoded rows */
};

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_ARTWORK_PNG_H_INCLUDED */
