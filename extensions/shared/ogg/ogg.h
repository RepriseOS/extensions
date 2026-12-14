/* SPDX-License-Identifier: GPL-3.0-only */

/* Ogg pages (RFC 3533) for the codec library's framer: the packets of one
 * logical stream as chunks, and a seek that bisects the file on pages. The
 * format on top knows the packets: it tells a packet's duration from its
 * bytes, keeps or drops the header packets and maps granules to frames.
 * Opus and Vorbis compile this file in. */

#ifndef OGG_H
#define OGG_H
#include "codec.h"
#include <stdint.h>

#define OGG_NO_GRANULE (-1LL)

struct ogg_io {
    uint32_t (*read)(void *context, uint64_t offset, void *buffer, uint32_t bytes);
    void *context;
    uint64_t size;
    void *(*alloc)(void *context, uint32_t bytes); /* for a format that keeps header packets */
};

/* A page header. */
struct ogg_page {
    uint64_t offset;
    int64_t granule;
    uint32_t serial;
    uint32_t crc;      /* the stored checksum */
    uint32_t bytes;    /* header, lacing and body */
    uint16_t header;   /* header and lacing */
    uint8_t segments;
    uint8_t continued; /* the body starts inside a packet */
    uint8_t first;     /* a beginning-of-stream page */
};

enum ogg_page_error { OGG_PAGE_OK, OGG_PAGE_TRUNCATED, OGG_PAGE_SHORT_READ, OGG_PAGE_CRC };
struct ogg_page_check {
    uint64_t offset;
    uint32_t expected, actual;
    enum ogg_page_error error;
};

/* The framer's state on one stream. */
struct ogg {
    struct ogg_io io;
    struct ogg_page_check tail_check;
    /* The duration of a packet in granule units, 0 when unknown. */
    uint32_t (*duration)(void *context, const uint8_t *packet, uint32_t bytes);
    void *context;
    uint32_t serial;
    uint64_t audio;      /* the file offset of the first page after the header packets */
    int64_t last;        /* the stream's last granule, once ogg_last_granule found it */
    /* The page whose packets are being handed out. */
    uint8_t lacing[255];
    uint8_t segments, segment;
    uint8_t in_page;
    uint8_t skip;         /* packets after a seek that end before the target: dropped */
    int64_t base;         /* the granule the next packet starts at */
    int64_t page_granule; /* the granule of the page being handed out */
};

/* Reads the page header at `offset`; 1 with *out set, 0 for anything else. */
int ogg_read_page(const struct ogg_io *io, uint64_t offset, struct ogg_page *out);
/* Reads one whole packet starting at segment `*segment` of the page at
 * `*offset` into `buffer`, following it onto the next pages, and moves
 * *offset and *segment past it. Returns its length, 0 at the end of the
 * stream; the bytes beyond `capacity` stay unread, so a call with capacity
 * 0 on copies of offset and segment measures a packet. For a format's open. */
int ogg_read_packet(const struct ogg_io *io, uint32_t serial, uint64_t *offset, uint8_t *segment,
                    uint8_t *buffer, uint32_t capacity);
/* 1 when the file starts with beginning-of-stream pages of more than one
 * logical stream, as a video file with its sound does. The framer hands out
 * one stream and drops a packet that another stream's page interrupts. A
 * format refuses such a file. */
int ogg_multiplexed(const struct ogg_io *io);
/* The last granule of the stream, from the last valid page at the file's
 * end, kept in ogg->last for the seek. */
enum ogg_tail_status {
    OGG_TAIL_OK, OGG_TAIL_NO_CAPTURE, OGG_TAIL_NO_STREAM, OGG_TAIL_NO_TIMESTAMP,
    OGG_TAIL_INVALID_PAGE, OGG_TAIL_READ_FAILED
};
int64_t ogg_last_granule(struct ogg *ogg, enum ogg_tail_status *status);

/* Starts framing at page 0. `audio` is where the first audio page starts. */
void ogg_start(struct ogg *ogg, const struct ogg_io *io, uint32_t serial, uint64_t audio,
               uint32_t (*duration)(void *context, const uint8_t *packet, uint32_t bytes),
               void *context);
/* The framer's next, as codec_framer defines it; out->frame is in granule
 * units. A page of another serial, or one failing its CRC, is dropped, as
 * are the first ogg->skip packets after a seek. */
int ogg_next(struct ogg *ogg, uint8_t *data, uint32_t bytes, uint64_t offset,
             struct codec_chunk *out);
/* Positions the framer at the page whose packets reach `granule`: *offset is
 * that page's file offset and *base the granule its first packet starts at.
 * *before, when given, is the page before it, whose granule is *base, or a
 * page of all zeros (bytes 0) when the framer lands on the first audio page
 * with *base 0. */
int ogg_seek(struct ogg *ogg, int64_t granule, uint64_t *offset, int64_t *base,
             struct ogg_page *before);
/* The lacing values of a page, for a look at its packets; 1 on success. */
int ogg_read_lacing(const struct ogg_io *io, const struct ogg_page *page, uint8_t *lacing);
/* The offsets within `page` of the packets that start on it, up to `most`
 * of them, in order; their count, 0 when the page cannot be read. */
int ogg_packet_starts(const struct ogg_io *io, const struct ogg_page *page, uint16_t *starts,
                      uint32_t most);

#endif
