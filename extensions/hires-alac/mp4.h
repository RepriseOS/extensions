/* SPDX-License-Identifier: GPL-3.0-only */

/* The Apple Lossless track of an MP4 file (.m4a): the decoder's
 * configuration, and the length, duration and file offset of each packet.
 * mp4_open reads what it needs through a read callback, so that the framer
 * can cut packets out of the bytes it is given without reading the disk.
 *
 * Per packet the table keeps its length in 2 bytes. Runs of packets that
 * follow one another in the file share one offset, and runs of packets of
 * the same duration share one entry. */

#ifndef ALAC_MP4_H
#define ALAC_MP4_H

#include <stdint.h>

enum {
    MP4_CONFIG_BYTES = 24, /* ALACSpecificConfig */
    MP4_FRAMES_MAX = 4096, /* the most frames per packet the decoder takes */
    MP4_PACKETS_MAX = 1u << 17, /* a 256 KB length table: 3.3 h at 44.1 kHz */
};

enum mp4_result {
    MP4_ALAC,     /* an Apple Lossless track the decoder can play */
    MP4_OTHER,    /* another codec, or ALAC the decoder does not take */
    MP4_INVALID,  /* a box or table that contradicts itself or the file */
    MP4_NO_MEMORY,
};

struct mp4_io {
    uint32_t (*read)(void *context, uint64_t offset, void *buffer, uint32_t bytes);
    void *(*alloc)(void *context, uint32_t bytes);
    void (*free)(void *context, void *block);
    void *context;
    uint64_t size;
};

/* A run of packets that lie back to back in the file. */
struct mp4_run {
    uint64_t offset;
    uint32_t packet;
};

/* A run of packets of the same duration, from the stts box. */
struct mp4_time {
    uint32_t count, delta;
};

/* The framer's position: the next packet, where it starts in the file, the
 * frame it starts at, and the runs it belongs to. */
struct mp4_cursor {
    uint64_t offset, frame;
    uint32_t packet, run, time, time_left;
};

struct mp4 {
    uint8_t config[MP4_CONFIG_BYTES];
    uint32_t rate, frame_length, largest;
    uint8_t bits, channels;
    uint64_t frames;
    uint32_t packets, run_count, time_count;
    uint16_t *sizes;
    struct mp4_run *runs;
    struct mp4_time *times;
    struct mp4_cursor cursor;
};

/* Fills *mp4 from the file. `accept`, when set, sees the configuration
 * before the tables are read, and a 0 from it makes the file MP4_OTHER. On
 * MP4_ALAC the tables are allocated through io; mp4_close frees them. On any
 * other result nothing stays allocated. */
enum mp4_result mp4_open(struct mp4 *mp4, const struct mp4_io *io,
                         int (*accept)(const struct mp4 *mp4));
void mp4_close(struct mp4 *mp4, const struct mp4_io *io);

/* The first packet in data[0..bytes), which hold the file from `offset` on,
 * with the codec library's codec_framer.next contract: 1 with the chunk set,
 * 0 with bytes to drop in *consumed or 0 when the packet needs more data.
 * Moves the cursor past a packet it returns. */
int mp4_next(struct mp4 *mp4, uint32_t bytes, uint64_t offset, uint32_t *start,
             uint32_t *length, uint32_t *consumed, uint64_t *frame, uint32_t *frames);

/* Moves the cursor to the packet that holds `frame`, and gives its offset and
 * first frame. Past the end, the last packet. */
void mp4_seek(struct mp4 *mp4, uint64_t frame, uint64_t *offset, uint64_t *start);

#endif
