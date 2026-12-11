/* SPDX-License-Identifier: GPL-3.0-only */

/* Ogg Vorbis streams for Tremor, packet by packet. The framer drops the
 * three header packets; the decoder reads the identification and setup
 * headers itself at start. An audio packet's length is (previous block size + its block
 * size) / 4, and the first packet after a start gives nothing; its block
 * size comes from the mode number in its first byte and the mode table at
 * the end of the setup header, which is read backwards from the framing
 * bit: every mode entry has 32 zero bits for window and transform type, so
 * the entries stand out, and the count before them confirms them. Without a
 * table the packets get length 0 and the page granules carry the position. */

#include "oggvorbis.h"
#include <string.h>

enum { MODE_BITS = 1 + 16 + 16 + 8, SKIP_MAX = 64 /* packets of a landing page a seek looks at */ };

static int is_header(const uint8_t *packet, uint32_t bytes, uint8_t type)
{
    return bytes >= 7 && packet[0] == type && !memcmp(packet + 1, "vorbis", 6);
}

/* Bits [at, at + count) of a packet, least significant bit first. */
static uint32_t bits_at(const uint8_t *packet, uint32_t at, uint32_t count)
{
    uint32_t value = 0;
    for (uint32_t i = 0; i < count; i++)
        value |= (uint32_t)(packet[(at + i) >> 3] >> ((at + i) & 7) & 1) << i;
    return value;
}

/* The mode table at the end of the setup header; 1 when it is consistent. */
static int read_modes(struct oggvorbis *v, const uint8_t *setup, uint32_t bytes)
{
    uint32_t end = bytes * 8;
    while (end && !bits_at(setup, end - 1, 1))
        end--; /* the framing bit is the last bit set */
    if (!end)
        return 0;
    end--;
    uint8_t flags[OGGVORBIS_MODES_MAX];
    uint32_t modes = 0;
    while (end >= MODE_BITS + 6 && modes < OGGVORBIS_MODES_MAX) {
        if (bits_at(setup, end - 24, 16) || bits_at(setup, end - 40, 16))
            break; /* window and transform types are 0 in every mode */
        flags[modes++] = (uint8_t)bits_at(setup, end - MODE_BITS, 1);
        end -= MODE_BITS;
    }
    if (!modes || bits_at(setup, end - 6, 6) + 1 != modes)
        return 0;
    for (uint32_t i = 0; i < modes; i++)
        v->long_block[i] = flags[modes - 1 - i];
    v->modes = (uint8_t)modes;
    v->mode_bits = 0;
    for (uint32_t n = modes - 1; n; n >>= 1)
        v->mode_bits++;
    return 1;
}

/* The block size of the audio packet whose first byte is `first`, 0 for a
 * header or without a mode table. */
static uint16_t block_size(const struct oggvorbis *v, uint8_t first)
{
    if (!v->modes || first & 1)
        return 0;
    uint32_t mode = bits_at(&first, 1, v->mode_bits);
    return v->blocksize[mode < v->modes ? v->long_block[mode] : 0];
}

static uint32_t duration(void *context, const uint8_t *packet, uint32_t bytes)
{
    struct oggvorbis *v = context;
    if (!bytes)
        return 0;
    uint16_t size = block_size(v, packet[0]);
    if (!size)
        return 0;
    uint32_t frames = v->previous ? ((uint32_t)v->previous + size) / 4 : 0;
    v->previous = size;
    return frames;
}

/* The block sizes of the last two packets that start on `page`, into
 * sizes[0] (the earlier) and sizes[1]; 0 for one that is unknown. */
static void sizes_before(const struct oggvorbis *v, const struct ogg_page *page, uint16_t sizes[2])
{
    const struct ogg_io *io = &v->ogg.io;
    uint8_t lacing[255], byte;
    sizes[0] = sizes[1] = 0;
    if (!page->bytes || !ogg_read_lacing(io, page, lacing))
        return;
    /* The last two packet starts on the page, from the lacing alone; only
     * their first bytes are read. */
    uint64_t at = page->offset + page->header, starts[2] = {0, 0};
    int starting = !page->continued; /* a packet starts at `at` */
    for (uint8_t i = 0; i < page->segments; i++) {
        if (starting) {
            starts[0] = starts[1];
            starts[1] = at;
        }
        at += lacing[i];
        starting = lacing[i] < 255;
    }
    for (int k = 0; k < 2; k++)
        if (starts[k] && io->read(io->context, starts[k], &byte, 1) == 1)
            sizes[k] = block_size(v, byte);
}

/* The block sizes of the first packets that start on `page`, up to `most`;
 * their count, with 0 for a size that is unknown. */
static int sizes_on(const struct oggvorbis *v, const struct ogg_page *page, uint16_t *sizes,
                    uint32_t most)
{
    const struct ogg_io *io = &v->ogg.io;
    uint16_t starts[SKIP_MAX];
    uint8_t byte;
    int count = page->bytes ? ogg_packet_starts(io, page, starts, most) : 0;
    for (int i = 0; i < count; i++)
        sizes[i] = io->read(io->context, page->offset + starts[i], &byte, 1) == 1
                       ? block_size(v, byte)
                       : 0;
    return count;
}

int oggvorbis_open(struct oggvorbis *v, const struct ogg_io *io)
{
    struct ogg_page page;
    uint8_t *ident = v->ident;
    uint64_t offset = 0;
    uint8_t segment = 0;
    memset(v, 0, sizeof *v);
    if (!ogg_read_page(io, 0, &page))
        return OGGVORBIS_NOT_VORBIS;
    int bytes = ogg_read_packet(io, page.serial, &offset, &segment, ident, OGGVORBIS_IDENT_BYTES);
    if (bytes != OGGVORBIS_IDENT_BYTES || !is_header(ident, (uint32_t)bytes, 1))
        return OGGVORBIS_NOT_VORBIS;
    if (ogg_multiplexed(io))
        return OGGVORBIS_UNPLAYABLE;
    v->channels = ident[11];
    v->rate = (uint32_t)ident[12] | (uint32_t)ident[13] << 8 | (uint32_t)ident[14] << 16 |
              (uint32_t)ident[15] << 24;
    v->blocksize[0] = (uint16_t)(1 << (ident[28] & 15));
    v->blocksize[1] = (uint16_t)(1 << (ident[28] >> 4));
    if (v->channels < 1 || v->channels > 2 || !v->rate || v->blocksize[0] < 64 ||
        v->blocksize[1] < v->blocksize[0] || v->blocksize[1] > 8192)
        return OGGVORBIS_UNPLAYABLE;
    /* The comment header, then the setup header with the mode table. */
    bytes = ogg_read_packet(io, page.serial, &offset, &segment, 0, 0);
    if (bytes <= 0)
        return OGGVORBIS_UNPLAYABLE;
    uint64_t at = offset;
    uint8_t seg = segment;
    bytes = ogg_read_packet(io, page.serial, &at, &seg, 0, 0); /* its length first */
    if (bytes <= 0 || bytes > OGGVORBIS_SETUP_MAX)
        return OGGVORBIS_UNPLAYABLE;
    v->setup = io->alloc(io->context, (uint32_t)bytes);
    if (!v->setup)
        return OGGVORBIS_NO_MEMORY;
    v->setup_bytes = (uint32_t)bytes;
    bytes = ogg_read_packet(io, page.serial, &offset, &segment, v->setup, v->setup_bytes);
    if (bytes != (int)v->setup_bytes || !is_header(v->setup, v->setup_bytes, 5))
        return OGGVORBIS_UNPLAYABLE;
    read_modes(v, v->setup, v->setup_bytes); /* without it the packets have no length */
    struct ogg_page setup_page;
    if (!ogg_read_page(io, offset, &setup_page))
        return OGGVORBIS_UNPLAYABLE;
    uint64_t audio = segment >= setup_page.segments ? offset + setup_page.bytes : offset;
    ogg_start(&v->ogg, io, page.serial, audio, duration, v);
    int64_t granule = ogg_last_granule(&v->ogg, NULL);
    if (granule <= 0)
        return OGGVORBIS_UNPLAYABLE;
    v->samples = (uint64_t)granule;
    return 0;
}

int oggvorbis_next(struct oggvorbis *v, uint8_t *data, uint32_t bytes, uint64_t offset,
                   struct codec_chunk *out)
{
    int found = ogg_next(&v->ogg, data, bytes, offset, out);
    if (found <= 0)
        return found;
    const uint8_t *packet = data + out->start;
    if (out->bytes >= 7 && packet[0] & 1 && !memcmp(packet + 1, "vorbis", 6))
        return 0; /* a header: dropped, consumed as it is */
    return 1;
}

/* Where the output of a decoder that starts at the first packet starting on
 * `page` begins: the end of that packet, counted back from the page's
 * granule over the packets that end on the page. 1 with *out set, 0 when a
 * size is unknown, when the page holds more packet starts than were read,
 * or on the stream's last page, whose granule may cut its last packet. */
static int first_end(const struct oggvorbis *v, const struct ogg_page *page, const uint16_t *on,
                     int count, int64_t *out)
{
    uint8_t lacing[255];
    if (count < 1 || count >= SKIP_MAX || page->granule == OGG_NO_GRANULE ||
        page->granule >= v->ogg.last || !ogg_read_lacing(&v->ogg.io, page, lacing))
        return 0;
    int ended = lacing[page->segments - 1] < 255 ? count : count - 1;
    if (ended < 1 || !on[0])
        return 0;
    int64_t end = page->granule;
    for (int i = ended - 1; i > 0; i--) {
        if (!on[i] || !on[i - 1])
            return 0;
        end -= ((uint32_t)on[i - 1] + on[i]) / 4;
    }
    *out = end;
    return 1;
}

/* The decoder's first packet after a seek gives no output: the one after
 * it does, from the middle of the first. The landing page's packets start
 * at the previous page's granule, or one packet length past it when the
 * previous page's last packet runs on to the landing page and the framer
 * drops it. The block sizes come from the packets' first bytes. When the
 * sizes before the landing page are unknown, the output start is counted
 * back from the landing page's granule. The packets of the landing page
 * whose output would end before the target are dropped too, so the decoder
 * starts within two packets of the pre-roll rather than at the page's
 * start. */
int oggvorbis_seek(struct oggvorbis *v, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    int64_t base;
    struct ogg_page before, landing;
    if (ogg_seek(&v->ogg, (int64_t)frame, offset, &base, &before))
        return -1;
    uint16_t sizes[2], on[SKIP_MAX];
    if (!before.bytes || !ogg_read_page(&v->ogg.io, *offset, &landing))
        landing.bytes = 0;
    sizes_before(v, &before, sizes);
    int count = sizes_on(v, &landing, on, SKIP_MAX);
    int torn = landing.bytes && landing.continued;
    /* position: where the first packet starting on the landing page begins;
     * previous: the block size of the packet before it. */
    int64_t position = base;
    uint16_t previous = sizes[1];
    if (torn) {
        if (sizes[0] && sizes[1])
            position += ((uint32_t)sizes[0] + sizes[1]) / 4;
        else
            previous = 0;
    }
    /* The framer runs its base and the previous block size through the
     * dropped packets itself. */
    v->previous = sizes[1];
    v->ogg.base = previous ? position : base;
    v->ogg.skip = 0;
    *start = (uint64_t)base;
    if (!count || !on[0])
        return 0;
    /* Decoding from packet k of the page, output starts at out(k): the
     * largest k that keeps it at or before the target. */
    int64_t out;
    if (previous) {
        out = position + ((uint32_t)previous + on[0]) / 4;
    } else if (first_end(v, &landing, on, count, &out)) {
        /* The first packet's length stays 0, so the second starts at out. */
        v->previous = 0;
        v->ogg.base = out;
    } else {
        return 0;
    }
    uint32_t k = 0;
    while (k + 1 < (uint32_t)count && on[k + 1]) {
        int64_t next = out + ((uint32_t)on[k] + on[k + 1]) / 4;
        if (next > (int64_t)frame)
            break;
        out = next;
        k++;
    }
    v->ogg.skip = (uint8_t)k;
    *start = (uint64_t)out;
    return 0;
}

/* ---- the decoder ---- */

int oggvorbis_decoder_init(struct oggvorbis_decoder *d, const struct oggvorbis *v)
{
    memset(d, 0, sizeof *d);
    vorbis_info_init(&d->info);
    /* The identification and setup headers, as Tremor wants them; the
     * comment header is optional to it. */
    ogg_packet ident = {(unsigned char *)v->ident, OGGVORBIS_IDENT_BYTES, 1, 0, -1, 0};
    ogg_packet setup = {v->setup, (long)v->setup_bytes, 0, 0, -1, 0};
    if (vorbis_synthesis_headerin(&d->info, &ident) || vorbis_synthesis_headerin(&d->info, &setup))
        return -1;
    if (d->info.channels < 1 || d->info.channels > 2 || vorbis_synthesis_init(&d->dsp, &d->info) ||
        vorbis_block_init(&d->dsp, &d->block))
        return -1;
    d->channels = (uint8_t)d->info.channels;
    d->ready = 1;
    return 0;
}

int oggvorbis_decode(struct oggvorbis_decoder *d, const uint8_t *chunk, uint32_t bytes,
                     int32_t **planes)
{
    ogg_packet op = {(unsigned char *)chunk, (long)bytes, 0, 0, -1, 0};
    if (!d->ready || vorbis_synthesis(&d->block, &op) ||
        vorbis_synthesis_blockin(&d->dsp, &d->block))
        return -1;
    ogg_int32_t **pcm;
    int frames = vorbis_synthesis_pcmout(&d->dsp, &pcm);
    if (frames <= 0)
        return 0;
    planes[0] = pcm[0];
    planes[1] = pcm[d->channels > 1];
    vorbis_synthesis_read(&d->dsp, frames);
    return frames;
}

void oggvorbis_reset(struct oggvorbis_decoder *d)
{
    if (d->ready)
        vorbis_synthesis_restart(&d->dsp);
}

void oggvorbis_decoder_clear(struct oggvorbis_decoder *d)
{
    if (d->ready) {
        vorbis_block_clear(&d->block);
        vorbis_dsp_clear(&d->dsp);
    }
    vorbis_info_clear(&d->info);
    d->ready = 0;
}
