/* SPDX-License-Identifier: GPL-3.0-only */

/* Ogg Opus streams (RFC 7845) for the libopus decoder. The framer hands out
 * the audio packets of the Ogg stream, one per chunk with its length from
 * the TOC byte, and keeps what OpusHead says for the decoder's start. Frames
 * count from the first sample after the pre-skip. A seek positions the
 * stream OGGOPUS_PREROLL frames early through the format's pre-roll, as
 * RFC 7845 asks for the decoder to settle.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/opus_source.c
 * (fca3a74) by morgenman. */

#include "oggopus.h"
#include "codeclib.h"
#include "opus.h"
#include <string.h>

enum {
    HEAD_BYTES = 19,         /* OpusHead without a channel mapping table */
    HEAD_BYTES_MAX = 19 + 2 + 2,
    TAGS_BYTES_MAX = 64,     /* enough of OpusTags to know it */
    SKIP_MAX = 64,           /* packets of a landing page a seek looks at */
};

static int is_head(const uint8_t *packet, uint32_t bytes)
{
    return bytes >= 8 && !memcmp(packet, "OpusHead", 8);
}

static int is_tags(const uint8_t *packet, uint32_t bytes)
{
    return bytes >= 8 && !memcmp(packet, "OpusTags", 8);
}

/* An audio packet's length at 48 kHz, 0 for one libopus rejects. */
static uint32_t duration(void *context, const uint8_t *packet, uint32_t bytes)
{
    (void)context;
    if (!bytes || is_head(packet, bytes) || is_tags(packet, bytes))
        return 0;
    int frames =
        opus_packet_get_nb_samples(packet, (opus_int32)(bytes < 2 ? bytes : 2), OGGOPUS_RATE);
    return frames > 0 ? (uint32_t)frames : 0;
}

/* OpusHead from the first page: its bytes into `head`, the stream's serial
 * and where the next packet starts. The packet's length, or a status. */
static int read_head(const struct ogg_io *io, uint8_t *head, uint32_t *serial, uint64_t *offset,
                     uint8_t *segment)
{
    struct ogg_page page;
    *offset = 0;
    *segment = 0;
    if (!ogg_read_page(io, 0, &page))
        return OGGOPUS_NOT_OPUS;
    *serial = page.serial;
    int bytes = ogg_read_packet(io, page.serial, offset, segment, head, HEAD_BYTES_MAX);
    if (bytes < HEAD_BYTES || !is_head(head, (uint32_t)bytes))
        return OGGOPUS_NOT_OPUS;
    uint8_t channels = head[9];
    if ((head[8] >> 4) || channels < 1 || channels > 2 || head[18] > 1)
        return OGGOPUS_UNPLAYABLE;
    /* Mapping family 1 plays when it describes one stream in channel order. */
    if (head[18] == 1) {
        if (bytes < HEAD_BYTES + 2 + channels || head[19] != 1 || head[20] != channels - 1)
            return OGGOPUS_UNPLAYABLE;
        for (uint32_t i = 0; i < channels; i++)
            if (head[21 + i] != i)
                return OGGOPUS_UNPLAYABLE;
    }
    return bytes;
}

int oggopus_open(struct oggopus *opus, const struct ogg_io *io)
{
    uint8_t head[HEAD_BYTES_MAX];
    uint32_t serial;
    uint64_t offset;
    uint8_t segment;
    memset(opus, 0, sizeof *opus);
    int bytes = read_head(io, head, &serial, &offset, &segment);
    if (bytes < 0)
        return bytes;
    if (ogg_multiplexed(io))
        return OGGOPUS_UNPLAYABLE;
    opus->channels = head[9];
    opus->preskip = (uint16_t)(head[10] | head[11] << 8);
    opus->gain = (int16_t)(head[16] | head[17] << 8);
    /* OpusTags ends on a page boundary, and the audio starts on the page after. */
    uint8_t tags[TAGS_BYTES_MAX];
    bytes = ogg_read_packet(io, serial, &offset, &segment, tags, sizeof tags);
    if (bytes < 8 || !is_tags(tags, 8))
        return OGGOPUS_UNPLAYABLE;
    struct ogg_page tags_page;
    if (!ogg_read_page(io, offset, &tags_page))
        return OGGOPUS_UNPLAYABLE;
    uint64_t audio = segment >= tags_page.segments ? offset + tags_page.bytes : offset;
    ogg_start(&opus->ogg, io, serial, audio, duration, 0);
    int64_t granule = ogg_last_granule(&opus->ogg);
    if (granule <= opus->preskip)
        return OGGOPUS_UNPLAYABLE;
    opus->samples = (uint64_t)granule - opus->preskip;
    return 0;
}

int oggopus_next(struct oggopus *opus, uint8_t *data, uint32_t bytes, uint64_t offset,
                 struct codec_chunk *out)
{
    int found = ogg_next(&opus->ogg, data, bytes, offset, out);
    if (found <= 0)
        return found;
    const uint8_t *packet = data + out->start;
    if (is_head(packet, out->bytes) || is_tags(packet, out->bytes))
        return 0; /* the headers: dropped, consumed as they are */
    out->frame = out->frame > opus->preskip ? out->frame - opus->preskip : 0;
    return 1;
}

/* When the landing page starts inside a packet, the framer drops that
 * packet: the first one it hands out starts one packet length after the
 * previous page's granule. That packet's TOC byte is the last packet start
 * on the previous page. The packets of the landing page that end before the
 * target are dropped too, by their TOC bytes, so the decoder starts within
 * one packet of the pre-roll rather than at the page's start. */
int oggopus_seek(struct oggopus *opus, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    const struct ogg_io *io = &opus->ogg.io;
    struct ogg_page before, landing;
    int64_t base, target = (int64_t)frame + opus->preskip;
    if (ogg_seek(&opus->ogg, target, offset, &base, &before))
        return -1;
    uint8_t lacing[255], toc[2] = {0, 0};
    if (!before.bytes || !ogg_read_page(io, *offset, &landing))
        landing.bytes = 0;
    if (landing.bytes && landing.continued && ogg_read_lacing(io, &before, lacing)) {
        uint64_t at = before.offset + before.header, last = 0;
        int starting = !before.continued;
        for (uint8_t i = 0; i < before.segments; i++) {
            if (starting)
                last = at;
            at += lacing[i];
            starting = lacing[i] < 255;
        }
        if (last && io->read(io->context, last, toc, 2) == 2) {
            int frames = opus_packet_get_nb_samples(toc, 2, OGGOPUS_RATE);
            if (frames > 0)
                base += frames;
        }
    }
    /* The framer counts the dropped packets' lengths into its base itself. */
    opus->ogg.base = base;
    uint16_t starts[SKIP_MAX];
    int count = landing.bytes ? ogg_packet_starts(io, &landing, starts, SKIP_MAX) : 0;
    uint8_t skip = 0;
    for (int i = 0; i < count; i++) {
        if (io->read(io->context, landing.offset + starts[i], toc, 2) != 2)
            break;
        int frames = opus_packet_get_nb_samples(toc, 2, OGGOPUS_RATE);
        if (frames <= 0 || base + frames > target)
            break;
        base += frames;
        skip++;
    }
    opus->ogg.skip = skip;
    if (base <= opus->preskip) {
        /* With *start 0 the decoder drops the pre-skip, which only the
         * first audio page starts with. Packets that start inside the
         * pre-skip follow a first page shorter than the pre-skip; the seek
         * lands on the first page then. */
        *offset = opus->ogg.audio;
        opus->ogg.base = 0;
        opus->ogg.skip = 0;
        base = opus->preskip;
    }
    *start = (uint64_t)base - opus->preskip;
    return 0;
}

/* ---- the decoder ---- */

enum { PACKET_ROOM_STEP = 1024 };

int oggopus_decoder_init(struct oggopus_decoder *d, const struct oggopus *opus)
{
    d->channels = opus->channels;
    d->preskip = opus->preskip;
    d->skip = opus->preskip; /* dropped at the start */
    d->count = d->next = 0;
    d->plane_frames = OGGOPUS_FRAME_FRAMES;
    d->pcm = _ogg_malloc(2 * OGGOPUS_FRAME_FRAMES * sizeof *d->pcm);
    if (!d->pcm || opus_decoder_init(d->decoder, OGGOPUS_RATE, d->channels) != OPUS_OK)
        return -1;
    if (opus->gain)
        opus_decoder_ctl(d->decoder, OPUS_SET_GAIN(opus->gain));
    return 0;
}

void oggopus_decoder_clear(struct oggopus_decoder *d)
{
    if (d->pcm)
        _ogg_free(d->pcm);
    if (d->packet)
        _ogg_free(d->packet);
    d->pcm = 0;
    d->packet = 0;
    d->capacity = 0;
}

/* Planes of a whole packet, for a stream whose frames are longer than
 * OGGOPUS_FRAME_FRAMES. */
static int widen_planes(struct oggopus_decoder *d)
{
    int32_t *pcm = _ogg_malloc(2 * OGGOPUS_PACKET_FRAMES * sizeof *pcm);
    if (!pcm)
        return -1;
    _ogg_free(d->pcm);
    d->pcm = pcm;
    d->plane_frames = OGGOPUS_PACKET_FRAMES;
    return 0;
}

static int packet_room(struct oggopus_decoder *d, uint32_t bytes)
{
    if (bytes <= d->capacity)
        return 0;
    uint32_t capacity = (bytes + PACKET_ROOM_STEP - 1) / PACKET_ROOM_STEP * PACKET_ROOM_STEP;
    if (d->packet)
        _ogg_free(d->packet);
    d->capacity = 0;
    d->packet = _ogg_malloc(capacity);
    if (!d->packet)
        return -1;
    d->capacity = capacity;
    return 0;
}

/* One packet into the planes: its frames after the pre-skip, or negative. */
static int decode_packet(struct oggopus_decoder *d, const uint8_t *packet, uint32_t bytes,
                         int32_t **planes)
{
    uint32_t room = d->plane_frames;
    int16_t *decoded = (int16_t *)(void *)(d->pcm + room);
    int frames = opus_decode(d->decoder, packet, (opus_int32)bytes, decoded, (int)room, 0);
    if (frames <= 0)
        return frames < 0 ? -1 : 0;
    uint32_t first = d->skip < (uint32_t)frames ? d->skip : (uint32_t)frames;
    d->skip -= first;
    /* The 16-bit samples sit in the second plane's bytes. Each plane fills
     * from the front and overwrites only samples already read. */
    int32_t *left = d->pcm, *right = d->pcm + room;
    if (d->channels == 1) {
        for (int i = 0; i < frames; i++)
            left[i] = decoded[i];
    } else {
        for (int i = 0; i < frames; i++)
            left[i] = decoded[2 * i];
        for (int i = 0; i < frames; i++)
            right[i] = decoded[2 * i + 1];
    }
    planes[0] = left + first;
    planes[1] = (d->channels == 1 ? left : right) + first;
    return frames - (int)first;
}

/* A packet that fits the planes decodes whole. A longer packet is copied:
 * the chunk goes back to the cache after this call. Each call then decodes
 * the copy's next frame as a packet of one frame. The byte in front of the
 * frame becomes the TOC byte with frame count code 0. That byte is a header
 * byte or the last byte of a frame already decoded. Each frame goes through
 * opus_decode_frame. The output matches decoding the whole packet. A frame
 * without output, inside the pre-skip or rejected, passes to the next frame:
 * the library ends the chunk at a call without frames. */
int oggopus_decode(struct oggopus_decoder *d, const uint8_t *chunk, uint32_t bytes,
                   int32_t **planes, int *more)
{
    int rejected = 0;
    if (chunk) {
        const uint8_t *frames[48];
        opus_int16 size[48];
        uint8_t toc;
        d->count = d->next = 0;
        int count = opus_packet_parse(chunk, (opus_int32)bytes, &toc, frames, size, 0);
        if (count <= 0)
            return -1;
        uint32_t length = (uint32_t)opus_packet_get_samples_per_frame(chunk, OGGOPUS_RATE);
        if (length > d->plane_frames && widen_planes(d))
            return -1;
        if ((uint32_t)count * length <= d->plane_frames)
            return decode_packet(d, chunk, bytes, planes);
        if (packet_room(d, bytes))
            return -1;
        memcpy(d->packet, chunk, bytes);
        for (int i = 0; i < count; i++) {
            d->offset[i] = (uint32_t)(frames[i] - chunk);
            d->size[i] = size[i];
        }
        d->toc = toc & 0xfc;
        d->count = (uint8_t)count;
    }
    while (d->next < d->count) {
        uint8_t *frame = d->packet + d->offset[d->next];
        frame[-1] = d->toc;
        int frames = decode_packet(d, frame - 1, (uint32_t)d->size[d->next] + 1, planes);
        d->next++;
        if (frames > 0) {
            *more = d->next < d->count;
            return frames;
        }
        rejected |= frames < 0;
    }
    return chunk && !rejected ? 0 : -1;
}

void oggopus_reset(struct oggopus_decoder *d, uint64_t start)
{
    opus_decoder_ctl(d->decoder, OPUS_RESET_STATE);
    d->skip = start ? 0 : d->preskip;
    d->count = d->next = 0;
}
