/* SPDX-License-Identifier: GPL-3.0-only */

/* Ogg page framing. A page is taken whole, after its CRC, so every packet
 * that completes on it is at hand; a packet that runs on to the next page is
 * joined by moving the continuation down over that page's header. A page's
 * granule position is the stream position after its last complete packet,
 * so the packets completing on a page start at the previous page's granule,
 * each after the durations of the ones before it. A seek probes the file
 * where the granules found so far put the target, then walks the last pages
 * by their headers.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/opus_source.c
 * (fca3a74) by morgenman. */

#include "ogg.h"
#include "osos-2.0.5.h"
#include <string.h>

enum {
    PAGE_HEADER = 27,
    SCAN_BYTES = 512, /* stack space on the player and stream-cache tasks */
    CRC_BYTES = 512,
    BISECT_WINDOW = 65536, /* probe until the target is this close, then walk */
    PROBES_MAX = 32,       /* probes of one seek, with a bisection after each poor one */
    TAIL_BYTES = 1 << 17,  /* searched for the last page */
};

static uint32_t le32(const uint8_t *at)
{
    return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* Ogg's CRC-32 has the polynomial of Crc32Msb_Table, which the firmware fills at boot.
 * The framer runs it over every byte of the file. */
static uint32_t crc_update(uint32_t crc, const uint8_t *at, uint32_t bytes)
{
    while (bytes--)
        crc = crc << 8 ^ Crc32Msb_Table[(crc >> 24) ^ *at++];
    return crc;
}

/* The page header in head[0..bytes); 1 with *out set from it and the lacing
 * values that follow the header, 0 for anything else. */
static int parse_page(const uint8_t *head, uint32_t bytes, struct ogg_page *out)
{
    if (bytes < PAGE_HEADER || memcmp(head, "OggS", 4) || head[4])
        return 0;
    uint8_t segments = head[26];
    if (bytes < (uint32_t)PAGE_HEADER + segments)
        return 0;
    uint32_t body = 0;
    for (int i = 0; i < segments; i++)
        body += head[PAGE_HEADER + i];
    out->granule = (int64_t)((uint64_t)le32(head + 10) << 32 | le32(head + 6));
    out->serial = le32(head + 14);
    out->crc = le32(head + 22);
    out->header = (uint16_t)(PAGE_HEADER + segments);
    out->segments = segments;
    out->bytes = out->header + body;
    out->continued = head[5] & 1;
    out->first = head[5] >> 1 & 1;
    return 1;
}

int ogg_read_page(const struct ogg_io *io, uint64_t offset, struct ogg_page *out)
{
    uint8_t head[PAGE_HEADER + 255];
    uint32_t got = offset < io->size ? io->read(io->context, offset, head, sizeof head) : 0;
    if (!parse_page(head, got, out))
        return 0;
    out->offset = offset;
    return 1;
}

/* 1 when the whole page matches its CRC. It reads in small pieces, in file
 * order, to keep the stack short. */
static int page_valid(const struct ogg_io *io, const struct ogg_page *page,
                      struct ogg_page_check *check)
{
    uint8_t chunk[CRC_BYTES];
    uint32_t crc = 0, done = 0;
    check->offset = page->offset;
    if (page->bytes > io->size - page->offset) {
        check->error = OGG_PAGE_TRUNCATED;
        check->expected = page->bytes;
        check->actual = (uint32_t)(io->size - page->offset);
        return 0;
    }
    while (done < page->bytes) {
        uint32_t take = page->bytes - done < CRC_BYTES ? page->bytes - done : CRC_BYTES;
        uint32_t got = io->read(io->context, page->offset + done, chunk, take);
        if (got != take) {
            check->error = OGG_PAGE_SHORT_READ;
            check->offset += done;
            check->expected = take;
            check->actual = got;
            return 0;
        }
        if (done == 0)
            memset(chunk + 22, 0, 4); /* the CRC field counts as zero */
        crc = crc_update(crc, chunk, take);
        done += take;
    }
    if (crc == page->crc)
        return 1;
    check->error = OGG_PAGE_CRC;
    check->expected = page->crc;
    check->actual = crc;
    return 0;
}

/* The page whose capture pattern is at window[at] of the window read from
 * `offset`: parsed from the window when its header lies inside it, else
 * read again. 1 with *out set. */
static int page_in_window(const struct ogg_io *io, const uint8_t *window, uint32_t got,
                          uint32_t at, uint64_t offset, struct ogg_page *out)
{
    if (got - at >= PAGE_HEADER && got - at >= (uint32_t)PAGE_HEADER + window[at + 26]) {
        if (!parse_page(window + at, got - at, out))
            return 0;
        out->offset = offset + at;
        return 1;
    }
    return ogg_read_page(io, offset + at, out);
}

/* The first page of `serial` at or after `offset` and before `limit` whose
 * granule is set; 0 when none. The CRC is not checked: a seek lands near
 * the target at worst one page off, and the framer checks every page it
 * reads. */
static int find_page(const struct ogg_io *io, uint32_t serial, uint64_t offset, uint64_t limit,
                     struct ogg_page *out)
{
    uint8_t chunk[SCAN_BYTES];
    while (offset < limit) {
        uint32_t got = io->read(io->context, offset, chunk, SCAN_BYTES);
        if (got < 4)
            return 0;
        for (uint32_t i = 0; i + 4 <= got && offset + i < limit; i++) {
            if (chunk[i] != 'O' || memcmp(chunk + i, "OggS", 4))
                continue;
            if (page_in_window(io, chunk, got, i, offset, out) && out->serial == serial &&
                out->granule != OGG_NO_GRANULE)
                return 1;
        }
        offset += got - 3;
    }
    return 0;
}

int ogg_read_packet(const struct ogg_io *io, uint32_t serial, uint64_t *offset, uint8_t *segment,
                    uint8_t *buffer, uint32_t capacity)
{
    uint32_t length = 0;
    for (;;) {
        struct ogg_page page;
        uint8_t lacing[255];
        if (!ogg_read_page(io, *offset, &page))
            return 0;
        if (page.serial != serial) {
            *offset += page.bytes;
            *segment = 0;
            continue;
        }
        if (io->read(io->context, *offset + PAGE_HEADER, lacing, page.segments) != page.segments)
            return 0;
        uint64_t at = *offset + page.header;
        for (uint8_t i = 0; i < *segment; i++)
            at += lacing[i];
        while (*segment < page.segments) {
            uint8_t lace = lacing[(*segment)++];
            if (length < capacity) {
                uint32_t take = capacity - length;
                if (take > lace)
                    take = lace;
                if (take && io->read(io->context, at, buffer + length, take) != take)
                    return 0;
            }
            length += lace;
            at += lace;
            if (lace < 255)
                return (int)length;
        }
        /* The packet goes on at the next page. */
        *offset += page.bytes;
        *segment = 0;
    }
}

/* All beginning-of-stream pages come first in a file (RFC 3533), so a
 * second one right after page 0 shows another stream. */
int ogg_multiplexed(const struct ogg_io *io)
{
    struct ogg_page page;
    return ogg_read_page(io, 0, &page) && page.first && ogg_read_page(io, page.bytes, &page) &&
           page.first;
}

/* Backwards from the file's end, window by window, to the last whole page
 * of the stream with a granule that passes its CRC. */
int64_t ogg_last_granule(struct ogg *ogg, enum ogg_tail_status *status)
{
    uint8_t window[SCAN_BYTES];
    struct ogg_page page;
    const struct ogg_io *io = &ogg->io;
    enum ogg_tail_status reached = OGG_TAIL_NO_CAPTURE;
    uint64_t end = io->size, stop = io->size > TAIL_BYTES ? io->size - TAIL_BYTES : 0;
    if (stop < ogg->audio)
        stop = ogg->audio;
    ogg->last = OGG_NO_GRANULE;
    ogg->tail_check.error = OGG_PAGE_OK;
    while (end > stop && ogg->last == OGG_NO_GRANULE) {
        uint64_t from = end - stop > SCAN_BYTES ? end - SCAN_BYTES : stop;
        uint32_t got = io->read(io->context, from, window, (uint32_t)(end - from));
        if (got != end - from) {
            reached = OGG_TAIL_READ_FAILED;
            break;
        }
        if (got < 4)
            break;
        for (uint32_t i = got - 3; i-- > 0;) {
            if (window[i] != 'O' || memcmp(window + i, "OggS", 4))
                continue;
            if (reached < OGG_TAIL_NO_STREAM)
                reached = OGG_TAIL_NO_STREAM;
            if (!page_in_window(io, window, got, i, from, &page) || page.serial != ogg->serial)
                continue;
            if (reached < OGG_TAIL_NO_TIMESTAMP)
                reached = OGG_TAIL_NO_TIMESTAMP;
            if (page.granule == OGG_NO_GRANULE)
                continue;
            reached = OGG_TAIL_INVALID_PAGE;
            struct ogg_page_check check;
            if (!page_valid(io, &page, &check)) {
                if (ogg->tail_check.error == OGG_PAGE_OK)
                    ogg->tail_check = check;
                continue;
            }
            ogg->last = page.granule;
            reached = OGG_TAIL_OK;
            break;
        }
        if (from == stop)
            break;
        end = from + 3; /* a capture pattern split by the window edge is seen whole */
    }
    if (status)
        *status = reached;
    return ogg->last;
}

void ogg_start(struct ogg *ogg, const struct ogg_io *io, uint32_t serial, uint64_t audio,
               uint32_t (*duration)(void *context, const uint8_t *packet, uint32_t bytes),
               void *context)
{
    memset(ogg, 0, sizeof *ogg);
    ogg->io = *io;
    ogg->serial = serial;
    ogg->audio = audio;
    ogg->duration = duration;
    ogg->context = context;
}

/* The page at data[at..): 1 with *page set when it is whole, of this stream
 * and passes its CRC, with `*skip` bytes to drop when it is to be dropped,
 * else 0 with *skip 0 when more bytes are needed. Pages ending at or before
 * `*checked` passed their CRC in an earlier pass over the same bytes; a
 * page that passes moves *checked past it. */
static int take_page(const struct ogg *ogg, uint8_t *data, uint32_t bytes, uint32_t at,
                     uint32_t *checked, struct ogg_page *page, uint32_t *skip)
{
    *skip = 0;
    if (bytes - at < PAGE_HEADER)
        return 0;
    if (memcmp(data + at, "OggS", 4) || data[at + 4]) {
        /* Up to the next capture pattern; a partial one at the end waits. */
        uint32_t i = at + 1;
        while (i + 4 <= bytes && memcmp(data + i, "OggS", 4))
            i++;
        *skip = (i + 4 <= bytes ? i : bytes - 3) - at;
        return 0;
    }
    if (!parse_page(data + at, bytes - at, page) || bytes - at < page->bytes)
        return 0;
    if (at + page->bytes > *checked) {
        uint8_t saved[4];
        memcpy(saved, data + at + 22, 4);
        memset(data + at + 22, 0, 4);
        uint32_t crc = crc_update(0, data + at, page->bytes);
        memcpy(data + at + 22, saved, 4);
        if (page->crc != crc) {
            *skip = 1;
            return 0;
        }
        *checked = at + page->bytes;
    }
    if (page->serial != ogg->serial) {
        *skip = page->bytes;
        return 0;
    }
    page->offset = at;
    return 1;
}

/* The packet from segment o->segment of the page at hand, whose body starts
 * at data[at] and whose header the caller took already: 1 with *length,
 * the input used up in *consumed and the state moved past it. With `move`
 * the continuation on each following page is moved down over that page's
 * header, so the packet ends up contiguous at data[start]; a first pass
 * without `move` finds out whether the whole packet is at hand, so that no
 * byte moves before that is known. 0 when a page is incomplete or missing:
 * with *consumed 0 the caller needs more bytes, else the packet is torn and
 * *consumed bytes go. */
static int assemble(const struct ogg *ogg, struct ogg *o, uint8_t *data, uint32_t bytes,
                    uint32_t start, uint32_t at, int move, uint32_t *checked, uint32_t *length,
                    uint32_t *consumed)
{
    struct ogg_page page;
    uint32_t skip;
    *length = 0;
    for (;;) {
        while (o->segment < o->segments) {
            uint8_t lace = o->lacing[o->segment++];
            *length += lace;
            at += lace;
            if (lace < 255) {
                *consumed = at;
                return 1;
            }
        }
        /* The packet goes on at the next page. */
        if (!take_page(ogg, data, bytes, at, checked, &page, &skip)) {
            *consumed = skip ? at : 0; /* torn without a page of the stream, or short of bytes */
            o->in_page = 0;
            if (o->page_granule != OGG_NO_GRANULE)
                o->base = o->page_granule;
            return 0;
        }
        if (!page.continued) {
            *consumed = at; /* a page went missing: drop the torn packet */
            o->in_page = 0;
            if (o->page_granule != OGG_NO_GRANULE)
                o->base = o->page_granule;
            return 0;
        }
        memcpy(o->lacing, data + at + PAGE_HEADER, page.segments);
        o->segments = page.segments;
        o->segment = 0;
        o->page_granule = page.granule;
        if (move) {
            uint32_t part = 0;
            uint8_t i = 0;
            while (i < o->segments && o->lacing[i] == 255)
                part += o->lacing[i++];
            if (i < o->segments)
                part += o->lacing[i];
            memmove(data + start + *length, data + at + page.header, part);
        }
        at += page.header;
    }
}

int ogg_next(struct ogg *ogg, uint8_t *data, uint32_t bytes, uint64_t offset,
             struct codec_chunk *out)
{
    struct ogg o = *ogg; /* committed on success only */
    struct ogg_page page;
    uint32_t at = 0, skip, length, consumed, checked = 0;
    (void)offset;
    out->consumed = 0;
    if (!o.in_page) {
        if (!take_page(ogg, data, bytes, 0, &checked, &page, &skip)) {
            out->consumed = skip;
            return 0;
        }
        memcpy(o.lacing, data + PAGE_HEADER, page.segments);
        o.segments = page.segments;
        o.segment = 0;
        o.page_granule = page.granule;
        o.in_page = 1;
        at = page.header;
        if (page.continued) {
            /* The rest of a packet whose start is behind the framer. */
            while (o.segment < o.segments && o.lacing[o.segment] == 255)
                at += o.lacing[o.segment++];
            if (o.segment < o.segments)
                at += o.lacing[o.segment++];
            if (o.segment == o.segments) {
                /* The whole page is inside that packet. */
                if (page.granule != OGG_NO_GRANULE)
                    ogg->base = page.granule;
                out->consumed = page.bytes;
                return 0;
            }
        }
    }
    uint32_t start = at;
    struct ogg probe = o;
    if (!assemble(ogg, &probe, data, bytes, start, at, 0, &checked, &length, &consumed)) {
        out->consumed = consumed;
        if (consumed)
            *ogg = probe;
        return 0;
    }
    assemble(ogg, &o, data, bytes, start, at, 1, &checked, &length, &consumed);
    out->start = start;
    out->bytes = length;
    out->consumed = consumed;
    out->frames = o.duration ? o.duration(o.context, data + start, length) : 0;
    out->frame = (uint64_t)(o.base < 0 ? 0 : o.base);
    o.base += out->frames;
    if (o.segment == o.segments) {
        o.in_page = 0;
        if (o.page_granule != OGG_NO_GRANULE)
            o.base = o.page_granule; /* a page where no packet ends has none */
    }
    int keep = !o.skip;
    if (o.skip)
        o.skip--;
    *ogg = o;
    return keep;
}

int ogg_read_lacing(const struct ogg_io *io, const struct ogg_page *page, uint8_t *lacing)
{
    return io->read(io->context, page->offset + PAGE_HEADER, lacing, page->segments) ==
           page->segments;
}

/* Each probe lands where the granules found so far put the target, as the
 * pages of a stream are near one bitrate; a probe next to the target leaves
 * most of the range, so only two poor probes in a row bring one in the
 * middle. The last pages up to the target are walked by their headers. */
int ogg_seek(struct ogg *ogg, int64_t granule, uint64_t *offset, int64_t *base,
             struct ogg_page *before)
{
    const struct ogg_io *io = &ogg->io;
    struct ogg_page page, found = {0};
    uint64_t low = ogg->audio, high = io->size;
    int64_t low_granule = 0, high_granule = ogg->last;
    *offset = ogg->audio;
    *base = 0;
    if (granule > 0) {
        int poor = 0; /* probes in a row that left more than half of the range */
        for (int probes = 0; probes < PROBES_MAX && high - low > BISECT_WINDOW; probes++) {
            uint64_t guess, span = high - low;
            if (poor > 1 || high_granule <= low_granule || granule >= high_granule) {
                guess = low + span / 2;
            } else {
                /* The target's place in the range, in 1/65536, in 32-bit arithmetic. */
                uint64_t num = (uint64_t)(granule - low_granule),
                         den = (uint64_t)(high_granule - low_granule);
                uint32_t drop = 0;
                while (den >> drop > 0xffff)
                    drop++;
                uint64_t ratio = ((uint32_t)(num >> drop) << 16) / (uint32_t)(den >> drop);
                guess = low + (ratio * span >> 16);
                if (guess < low + BISECT_WINDOW / 2)
                    guess = low + BISECT_WINDOW / 2;
                else if (guess > high - BISECT_WINDOW / 2)
                    guess = high - BISECT_WINDOW / 2;
            }
            if (!find_page(io, ogg->serial, guess, high, &page)) {
                high = guess; /* no page starts from the guess on */
            } else if (page.granule > granule) {
                high = page.offset;
                high_granule = page.granule;
            } else {
                low = page.offset;
                low_granule = page.granule;
                found = page;
            }
            poor = high - low > span / 2 ? poor + 1 : 0;
        }
        /* The last page at or before the target within the window. */
        uint64_t from = found.bytes ? found.offset + found.bytes : low;
        while (find_page(io, ogg->serial, from, high, &page) && page.granule <= granule) {
            found = page;
            from = page.offset + page.bytes;
        }
        if (found.bytes) {
            *offset = found.offset + found.bytes;
            *base = found.granule;
        }
    }
    if (before)
        *before = found;
    ogg->in_page = 0;
    ogg->base = *base;
    ogg->skip = 0;
    return 0;
}

int ogg_packet_starts(const struct ogg_io *io, const struct ogg_page *page, uint16_t *starts,
                      uint32_t most)
{
    uint8_t lacing[255];
    uint32_t count = 0, at = page->header;
    if (!page->bytes || !ogg_read_lacing(io, page, lacing))
        return 0;
    int starting = !page->continued;
    for (uint8_t i = 0; i < page->segments; i++) {
        if (starting && count < most)
            starts[count++] = (uint16_t)at;
        at += lacing[i];
        starting = lacing[i] < 255;
    }
    return (int)count;
}
