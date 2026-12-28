/* SPDX-License-Identifier: GPL-3.0-only */

/* The shared codec feeds native MeCCA mode 3 with SM1 input packets.
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/pump.c (fca3a74)
 * by morgenman. */

#include "decode.h"
#include "sm1.h"
#include "startup.h"
#include "osos-2.0.5.h"
#include "rate.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "stream.h"

extern rv_extension_handle codec_self;

struct decoder {
    const struct codec *codec;
    void *state;
    struct codec_format format;
    struct rate rate;
    uint32_t stream_id;
    uint32_t per_read;     /* the most frames one commit holds */
    uint32_t noise;
    uint8_t shift, dither, sm1_fir, fir_primed, fir_eof;
    uint8_t ended, fetched, mark_seek, parser_positioned;
    uint32_t seek_epoch;
    uint64_t position;     /* output frames delivered, from the stream's start */
    uint64_t fir_base;     /* output frame index where the current SM1 FIR run started */
    uint64_t fir_taken;    /* real source frames consumed in the current SM1 FIR run */
    uint32_t last_ms;      /* the last PCM block's start ms, which the End block repeats */
    uint64_t target;       /* the source frame a seek asked for: output before it is dropped */
    /* The planes the codec decoded into, and the frames the stages gave
     * from them, as far as taken. */
    int32_t *decoded[CODEC_PLANES];
    int32_t *planes[CODEC_PLANES];
    const struct codec_sm1_decoder *native;
    codec_pcm16_decoder decode_pcm16;
    const int16_t *pcm16;
    codec_interleaved_decoder decode_wide;
    const int32_t *wide;
    uint32_t pending, used;
    uint8_t more;          /* the codec has more output from the last chunk */
    /* Of the held sm1_pcm; NULL for a codec with packets of its own. */
    union sm1_packet *packet;
    uint8_t *stash;
};

static struct decoder live;
static uint32_t native_id = UINT32_MAX;
static int raw_order;
static volatile uint8_t fetching;
static uint32_t synthetic_id = UINT32_MAX;
static uint32_t raw_pending, raw_used;

static void cache_seek(struct decoder *d, uint32_t ms);

/* The next chunk of the stream: 1 with its bytes and StreamFrameFlags, 0 at
 * the stream's end. */
static int fetch(struct decoder *d, const uint8_t **chunk, uint32_t *bytes, uint32_t *flags)
{
    void *controller = StreamController_Get();
    uint32_t got = 0, ms = 0;
    void *data = 0;
    *flags = 0;
    int status;
    uint32_t started = startup_measuring ? Clock_GetMicroseconds() : 0;
    unsigned retry = 0;
    for (;;) {
        status = StreamController_FetchFrame(controller, d->stream_id, 0, 0, &got, &data, &ms, flags);
        if (!status && got)
            break;
        if (!status)
            StreamController_ReleaseFrame(controller, d->stream_id, 0);
        /* A repositioned stream can still be waiting for its first block.
         * MeCCA interprets an empty packet as end-of-track. */
        if ((d->fetched && !d->mark_seek) || retry == 6 || !decoder_sm1_stream(d->stream_id))
            break;
        ++retry;
        Scheduler_YieldOrDelay(10);
        if (!decoder_sm1_stream(d->stream_id))
            return 0;
    }
    if (startup_measuring)
        startup_fetch(status ? 0 : got, Clock_GetMicroseconds() - started, !d->fetched);
    if (status || !got)
        return 0;
    d->fetched = 1;
    if (*flags & StreamFrameFlags_AfterSeek)
        cache_seek(d, ms);
    d->parser_positioned = 0;
    *chunk = data;
    *bytes = got;
    return 1;
}

static void release(struct decoder *d)
{
    StreamController_ReleaseFrame(StreamController_Get(), d->stream_id, 0);
}

static void stop_codec(struct decoder *d)
{
    d->more = 0;
    if (d->codec && d->state)
        d->codec->decoder.stop(d->state);
    d->state = 0;
    if (!d->native && !d->sm1_fir)
        rate_free(&d->rate);
    d->native = 0;
    if (d->packet)
        sm1_pcm_release();
    d->packet = 0;
    d->sm1_fir = d->fir_primed = 0;
    raw_pending = raw_used = 0;
    d->pending = d->used = 0;
    d->codec = 0;
}

static const struct codec_sm1_decoder *native_for(const struct codec *codec,
                                                  const struct codec_format *f)
{
    const struct codec_sm1_decoder *native = codec_sm1_for(codec);
    return native && native->supports && !native->supports(f) ? 0 : native;
}

int decoder_plays_pcm(const struct codec *codec, const struct codec_format *format)
{
    return !native_for(codec, format);
}

/* 1 for an extension stream, 0 for Apple, -1 if the extension failed to start.
 * Hold the parser until the decoder has copied its initial state. */
static int configure_source(struct decoder *d, const uint8_t *format)
{
    const struct codec *codec;
    struct codec_format f;
    const void *framer;
    d->stream_id = Audio_CurrentStreamId;
    if (!stream_lookup(d->stream_id, &codec, &f, &framer))
        return 0;
    startup_boost();

    d->per_read = *(const uint32_t *)(const void *)(format + AudioDecodeFormat_frames_per_read);
    if (!d->per_read || d->per_read > STREAM_OUTPUT_FRAMES_MAX)
        d->per_read = STREAM_OUTPUT_FRAMES_MAX;
    int stages = rate_stages(f.rate);
    d->native = native_for(codec, &f);
    d->sm1_fir = !d->native && stages == 1;
    if (stages < 0 || (!d->native && !d->sm1_fir && rate_init(&d->rate, f.channels, (uint8_t)stages))) {
        rv_log_write(codec_self, RV_LOG_LEVEL_ERROR, "codec: configure: rate stage");
        stream_unhold(d->stream_id);
        rate_free(&d->rate);
        return -1;
    }
    if (d->native || d->sm1_fir)
        d->rate = (struct rate){.stages = (uint8_t)stages};
    d->decode_pcm16 = !stages && f.depth == 16 && f.bits <= 16 ? decoder_pcm16_for(codec) : 0;
    d->decode_wide = !stages && f.channels == 2 && f.bits > 16 ? decoder_interleaved_for(codec) : 0;
    struct sm1_pcm *pcm = d->native ? 0 : sm1_pcm_hold();
    int started = d->native || pcm ? codec->decoder.start(&d->state, &f, framer) : -1;
    stream_unhold(d->stream_id);
    if (started) {
        rv_log_write(codec_self, RV_LOG_LEVEL_ERROR,
                     "codec: configure: the codec's start failed");
        if (pcm)
            sm1_pcm_release();
        rate_free(&d->rate);
        return -1;
    }
    d->codec = codec;
    d->packet = pcm ? pcm->packet : 0;
    d->stash = pcm ? pcm->stash : 0;
    d->format = f;
    d->shift = (uint8_t)(f.depth - 16);
    d->dither = f.bits > 16;
    d->noise = (uint32_t)(uintptr_t)d ^ (uint32_t)f.frames;
    d->fir_primed = d->fir_eof = 0;
    d->fir_base = d->fir_taken = 0;
    raw_pending = raw_used = 0;
    d->fetched = d->mark_seek = d->parser_positioned = 0;
    d->seek_epoch = 0;
    d->position = 0;
    d->last_ms = 0;
    d->target = 0;
    d->ended = 0;
    return 1;
}

/* The first chunk after a seek: the codec and the stages start afresh, and
 * the output before the target is dropped. Audio_StartStream's seek to the
 * start before the first chunk resets the codec too. */
static void reset_source(struct decoder *d, uint64_t start, uint64_t target)
{
    if (d->fetched)
        startup_boost();
    d->codec->decoder.reset(d->state, start);
    if (!d->native && !d->sm1_fir)
        rate_reset(&d->rate);
    d->fir_primed = d->fir_eof = 0;
    raw_pending = raw_used = 0;
    d->pending = d->used = 0;
    d->position = rate_frames(d->rate.stages, start);
    d->fir_base = d->position;
    d->fir_taken = 0;
    d->target = target;
    d->ended = d->more = 0;
    d->mark_seek = 1;
    ++d->seek_epoch;
}

static int apply_seek(struct decoder *d)
{
    uint64_t start, target;
    if (!stream_take_seek(d->stream_id, &start, &target))
        return 0;
    reset_source(d, start, target);
    d->parser_positioned = 1;
    return 1;
}

static void cache_seek(struct decoder *d, uint32_t ms)
{
    if (!apply_seek(d) && !d->parser_positioned) {
        /* A seek within Apple's existing cache can bypass the parser. */
        uint64_t frame = (uint64_t)ms * d->format.rate / 1000;
        reset_source(d, frame, frame);
    }
}

/* Decodes the next chunk, or the next part of the last one, into the rate
 * stage. The chunk goes back to the cache as soon as the codec has read it:
 * the planes are the codec's own. 0 at the stream's end. */
static int feed_next(struct decoder *d)
{
    for (;;) {
        const uint8_t *chunk = 0;
        uint32_t bytes = 0, flags;
        int more = 0, fetched = !d->more;
        if (fetched) {
            if (!fetch(d, &chunk, &bytes, &flags))
                return 0;
        }
        int frames;
        if (d->decode_pcm16)
            frames = d->decode_pcm16(d->state, chunk, bytes, &d->pcm16, &more);
        else if (d->decode_wide)
            frames = d->decode_wide(d->state, chunk, bytes, &d->wide, &more);
        else
            frames = d->codec->decoder.decode(d->state, chunk, bytes, d->decoded, &more);
        if (fetched)
            release(d);
        d->more = (uint8_t)(more && frames > 0);
        if (frames <= 0)
            continue; /* a chunk without output, or a damaged one */
        if (d->decode_pcm16 || d->decode_wide) {
            d->pending = (uint32_t)frames;
        } else if (d->sm1_fir) {
            for (uint32_t c = 0; c < d->format.channels; ++c)
                d->planes[c] = d->decoded[c];
            d->pending = (uint32_t)frames;
        } else {
            rate_feed(&d->rate, d->decoded, (uint32_t)frames);
        }
        return 1;
    }
}

static int planar_packet(const struct decoder *d)
{
    return !d->dither && d->shift >= 9 && d->shift <= 14;
}

static uint32_t render(struct decoder *d, uint32_t limit)
{
    uint32_t frames = 0;
    uint64_t end = rate_frames(d->rate.stages, d->format.frames);
    while (frames < limit) {
        if (d->used == d->pending) {
            d->pending = rate_take(&d->rate, d->planes);
            d->used = 0;
            if (!d->pending) {
                uint32_t epoch = d->seek_epoch;
                if (!d->rate.ended && feed_next(d)) {
                    if (epoch != d->seek_epoch)
                        frames = 0; /* discard samples gathered before the seek */
                    continue;
                }
                if (epoch != d->seek_epoch)
                    frames = 0;
                rate_end(&d->rate);
                d->pending = rate_take(&d->rate, d->planes);
                if (!d->pending) {
                    d->ended = 1;
                    break;
                }
            }
        }
        uint32_t take = d->pending - d->used;
        if (take > limit - frames)
            take = limit - frames;
        /* Drop the pre-roll before a seek target and the frames past the end. */
        uint64_t target = rate_frames(d->rate.stages, d->target), at = d->position + frames;
        if (at < target) {
            d->used += target - at < take ? (uint32_t)(target - at) : take;
            d->position += target - at < take ? (uint32_t)(target - at) : take;
            continue;
        }
        if (at >= end) {
            d->used = d->pending;
            d->ended = 1;
            break;
        }
        if (take > end - at)
            take = (uint32_t)(end - at);
        uint32_t channels = d->format.channels;
        if (d->decode_pcm16) {
            const int16_t *src = d->pcm16 + channels * d->used;
            int16_t *dest = d->packet->packed.samples + frames * channels;
            memcpy(dest, src, take * channels * sizeof *src);
        } else if (d->decode_wide) {
            memcpy(d->packet->wide.samples + frames * 2, d->wide + d->used * 2,
                   take * 2 * sizeof *d->wide);
        } else if (planar_packet(d)) {
            for (uint32_t c = 0; c < channels; ++c)
                memcpy(d->packet->wide.samples + c * limit + frames,
                       d->planes[c] + d->used, take * sizeof(int32_t));
        } else {
            const int32_t *left = d->planes[0] + d->used;
            const int32_t *right = d->planes[channels - 1] + d->used;
            int32_t *dest = d->packet->wide.samples + frames * 2;
            uint32_t i = 0;
            for (; i + 4 <= take; i += 4, dest += 8) {
                int32_t l0 = left[i], r0 = right[i];
                int32_t l1 = left[i + 1], r1 = right[i + 1];
                int32_t l2 = left[i + 2], r2 = right[i + 2];
                int32_t l3 = left[i + 3], r3 = right[i + 3];
                dest[0] = l0;
                dest[1] = r0;
                dest[2] = l1;
                dest[3] = r1;
                dest[4] = l2;
                dest[5] = r2;
                dest[6] = l3;
                dest[7] = r3;
            }
            for (; i < take; ++i, dest += 2) {
                dest[0] = left[i];
                dest[1] = right[i];
            }
        }
        d->used += take;
        frames += take;
    }
    if (frames && frames < limit && planar_packet(d) && d->format.channels == 2) {
        int32_t *dest = d->packet->wide.samples;
        memmove(dest + frames, dest + limit, frames * sizeof *dest);
    }
    return frames;
}

int decoder_sm1_stream(uint32_t id)
{
    return id != UINT32_MAX && native_id == id;
}

static inline void put_le24(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
}

static inline void put_le24_pair(uint8_t *p, int32_t a, int32_t b, int32_t c, int32_t d)
{
    uint32_t u0 = (uint32_t)a & 0xffffffu;
    uint32_t u1 = (uint32_t)b & 0xffffffu;
    uint32_t u2 = (uint32_t)c & 0xffffffu;
    uint32_t u3 = (uint32_t)d & 0xffffffu;
    uint32_t *w = (uint32_t *)(void *)p;
    w[0] = u0 | (u1 << 24);
    w[1] = (u1 >> 8) | (u2 << 16);
    w[2] = (u2 >> 16) | (u3 << 8);
}

static uint64_t fir_end_out(const struct decoder *d)
{
    uint64_t end_out = rate_frames(1, d->format.frames);
    if (d->fir_eof) {
        uint64_t eof_end = d->fir_base + (d->fir_taken + 1) / 2;
        if (end_out > eof_end)
            end_out = eof_end;
    }
    return end_out;
}

static uint32_t render_fir(struct decoder *d, uint32_t limit, uint8_t *fir_flags)
{
restart:;
    uint32_t epoch = d->seek_epoch;
    uint64_t end_out = fir_end_out(d);
    if (d->position >= end_out) {
        d->ended = 1;
        return 0;
    }
    uint32_t skip = 0;
    if (!d->fir_primed) {
        uint64_t target_out = rate_frames(1, d->target);
        skip = target_out > d->position ? (uint32_t)(target_out - d->position) : 0;
        uint32_t extra = skip > 16 ? skip - 16 : 0;
        uint64_t drop = (uint64_t)extra * 2u;
        while (drop) {
            if (d->used == d->pending) {
                if (d->fir_eof || !feed_next(d)) {
                    d->fir_eof = 1;
                    d->ended = 1;
                    return 0;
                }
                d->used = 0;
                if (epoch != d->seek_epoch)
                    goto restart;
            }
            uint32_t avail = d->pending - d->used;
            uint32_t take = drop < avail ? (uint32_t)drop : avail;
            d->used += take;
            d->fir_taken += take;
            drop -= take;
        }
        d->position += extra;
        skip -= extra;
    }
    if (d->position + skip >= end_out) {
        d->ended = 1;
        return 0;
    }
    uint32_t avail_out = (uint32_t)(end_out - d->position - skip);
    if (!d->fir_primed && limit > SM1_FIR_PRIME_FRAMES)
        limit = SM1_FIR_PRIME_FRAMES;
    uint32_t n_out = limit < avail_out ? limit : avail_out;
    uint32_t prime = !d->fir_primed ? (15u + skip) * 2u : 0u;
    uint32_t src_need = prime + n_out * 2u;
    uint8_t *dest = d->packet->bytes + SM1_HEADER;
    uint32_t packed = 0, channels = d->format.channels;
    uint8_t shift = d->shift;
    while (packed < src_need) {
        if (d->used == d->pending) {
            if (d->fir_eof || !feed_next(d)) {
                d->fir_eof = 1;
                end_out = fir_end_out(d);
                if (d->position + skip >= end_out) {
                    d->ended = 1;
                    return 0;
                }
                avail_out = (uint32_t)(end_out - d->position - skip);
                if (n_out > avail_out)
                    n_out = avail_out;
                src_need = prime + n_out * 2u;
                if (packed < src_need)
                    memset(dest + packed * 6u, 0, (src_need - packed) * 6u);
                break;
            }
            d->used = 0;
            if (epoch != d->seek_epoch)
                goto restart;
        }
        uint32_t take = d->pending - d->used;
        if (take > src_need - packed)
            take = src_need - packed;
        const int32_t *left = d->planes[0] + d->used;
        const int32_t *right = d->planes[channels - 1] + d->used;
        uint8_t *p = dest + packed * 6u;
        uint32_t i = 0;
        if (shift > 8) {
            uint8_t rsh = (uint8_t)(shift - 8);
            if ((packed & 1u) && take) {
                put_le24(p, left[0] >> rsh);
                put_le24(p + 3, right[0] >> rsh);
                p += 6;
                i = 1;
            }
            for (; i + 2 <= take; i += 2, p += 12)
                put_le24_pair(p, left[i] >> rsh, right[i] >> rsh,
                              left[i + 1] >> rsh, right[i + 1] >> rsh);
            if (i < take) {
                put_le24(p, left[i] >> rsh);
                put_le24(p + 3, right[i] >> rsh);
            }
        } else if (shift < 8) {
            uint8_t lsh = (uint8_t)(8 - shift);
            if ((packed & 1u) && take) {
                put_le24(p, (int32_t)((uint32_t)left[0] << lsh));
                put_le24(p + 3, (int32_t)((uint32_t)right[0] << lsh));
                p += 6;
                i = 1;
            }
            for (; i + 2 <= take; i += 2, p += 12)
                put_le24_pair(p, (int32_t)((uint32_t)left[i] << lsh),
                              (int32_t)((uint32_t)right[i] << lsh),
                              (int32_t)((uint32_t)left[i + 1] << lsh),
                              (int32_t)((uint32_t)right[i + 1] << lsh));
            if (i < take) {
                put_le24(p, (int32_t)((uint32_t)left[i] << lsh));
                put_le24(p + 3, (int32_t)((uint32_t)right[i] << lsh));
            }
        } else {
            if ((packed & 1u) && take) {
                put_le24(p, left[0]);
                put_le24(p + 3, right[0]);
                p += 6;
                i = 1;
            }
            for (; i + 2 <= take; i += 2, p += 12)
                put_le24_pair(p, left[i], right[i], left[i + 1], right[i + 1]);
            if (i < take) {
                put_le24(p, left[i]);
                put_le24(p + 3, right[i]);
            }
        }
        d->used += take;
        d->fir_taken += take;
        packed += take;
    }
    *fir_flags = !d->fir_primed ? (uint8_t)((skip << 2) | 3u) : 1u;
    d->fir_primed = 1;
    d->position += skip;
    return n_out;
}

static uint32_t pull_raw(struct decoder *d, uint8_t *dest, uint32_t need)
{
    uint32_t got = 0;
    while (got < need) {
        if (raw_used < raw_pending) {
            uint32_t avail = raw_pending - raw_used;
            uint32_t take = need - got < avail ? need - got : avail;
            if (dest)
                memcpy(dest + got * 6u, d->stash + raw_used * 6u, take * 6u);
            raw_used += take;
            got += take;
            continue;
        }
        const uint8_t *chunk;
        uint32_t bytes, flags;
        uint32_t epoch = d->seek_epoch;
        if (!fetch(d, &chunk, &bytes, &flags))
            break;
        uint32_t frames = bytes / 6u;
        if (bytes % 6u || frames > SM1_FRAMES) {
            release(d);
            break;
        }
        if (epoch != d->seek_epoch) {
            memcpy(d->stash, chunk, frames * 6u);
            raw_used = 0;
            raw_pending = frames;
            release(d);
            return 0;
        }
        uint32_t take = need - got < frames ? need - got : frames;
        if (dest && take)
            memcpy(dest + got * 6u, chunk, take * 6u);
        uint32_t rem = frames - take;
        if (rem)
            memcpy(d->stash, chunk + take * 6u, rem * 6u);
        raw_used = 0;
        raw_pending = rem;
        release(d);
        got += take;
    }
    return got;
}

static uint32_t raw_packet_fir(struct decoder *d, uint32_t limit, uint8_t *fir_flags)
{
restart:;
    uint32_t epoch = d->seek_epoch;
    uint64_t end_out = fir_end_out(d);
    if (d->position >= end_out) {
        d->ended = 1;
        return 0;
    }
    uint32_t skip = 0;
    if (!d->fir_primed) {
        uint64_t target_out = rate_frames(1, d->target);
        skip = target_out > d->position ? (uint32_t)(target_out - d->position) : 0;
        uint32_t extra = skip > 16 ? skip - 16 : 0;
        if (extra) {
            uint32_t dropped = pull_raw(d, 0, extra * 2u);
            if (epoch != d->seek_epoch)
                goto restart;
            d->fir_taken += dropped;
            if (dropped < extra * 2u) {
                d->fir_eof = 1;
                d->ended = 1;
                return 0;
            }
        }
        d->position += extra;
        skip -= extra;
    }
    if (d->position + skip >= end_out) {
        d->ended = 1;
        return 0;
    }
    uint32_t avail_out = (uint32_t)(end_out - d->position - skip);
    if (!d->fir_primed && limit > SM1_FIR_PRIME_FRAMES)
        limit = SM1_FIR_PRIME_FRAMES;
    uint32_t n_out = limit < avail_out ? limit : avail_out;
    uint32_t prime = !d->fir_primed ? (15u + skip) * 2u : 0u;
    uint32_t src_need = prime + n_out * 2u;
    uint8_t *dest = d->packet->bytes + SM1_HEADER;
    uint32_t got = 0;
    if (!d->fir_eof) {
        got = pull_raw(d, dest, src_need);
        if (epoch != d->seek_epoch)
            goto restart;
        d->fir_taken += got;
        if (got < src_need) {
            d->fir_eof = 1;
            end_out = fir_end_out(d);
            if (d->position + skip >= end_out) {
                d->ended = 1;
                return 0;
            }
            avail_out = (uint32_t)(end_out - d->position - skip);
            if (n_out > avail_out)
                n_out = avail_out;
            src_need = prime + n_out * 2u;
        }
    }
    if (got < src_need)
        memset(dest + got * 6u, 0, (src_need - got) * 6u);
    *fir_flags = !d->fir_primed ? (uint8_t)((skip << 2) | 3u) : 1u;
    d->fir_primed = 1;
    d->position += skip;
    return n_out;
}

static uint32_t raw_packet(struct decoder *d)
{
    const uint8_t *chunk;
    uint32_t bytes, source_flags;
    while (fetch(d, &chunk, &bytes, &source_flags)) {
        uint32_t frames = bytes / 6;
        if (bytes % 6 || frames > SM1_FRAMES) {
            release(d);
            return 0;
        }
        uint64_t skip = d->target > d->position ? d->target - d->position : 0;
        if (skip > frames)
            skip = frames;
        d->position += skip;
        frames -= (uint32_t)skip;
        if (d->position >= d->format.frames)
            frames = 0;
        else if (frames > d->format.frames - d->position)
            frames = (uint32_t)(d->format.frames - d->position);
        memcpy(d->packet->bytes + SM1_HEADER, chunk + skip * 6, frames * 6);
        release(d);
        if (frames || d->position >= d->format.frames)
            return frames;
    }
    return 0;
}

const struct sm1_image *decoder_native_image(void)
{
    return live.native ? live.native->image : 0;
}

static int native_source_fetch(void *context, const uint8_t **data, uint32_t *bytes)
{
    uint32_t flags;
    return fetch(context, data, bytes, &flags);
}

static void native_source_release(void *context)
{
    release(context);
}

static uint32_t make_pcm_packet(struct decoder *d, uint32_t *bytes, uint8_t **out)
{
    uint32_t frames, width, mode, src_frames = 0;
    uint8_t fir_flags = 0;
    uint8_t *packet = d->packet->bytes;
    if (d->sm1_fir) {
        frames = raw_order ? raw_packet_fir(d, d->per_read, &fir_flags)
                           : render_fir(d, d->per_read, &fir_flags);
        width = 3;
        mode = raw_order ? (uint32_t)(raw_order - 1) : (d->dither ? 1u : 17u);
        uint32_t prime = (fir_flags & 2u) ? (uint32_t)(15u + (fir_flags >> 2)) : 0u;
        src_frames = (prime + frames) * 2u;
    } else if (raw_order) {
        frames = raw_packet(d);
        width = 3;
        mode = (uint32_t)(raw_order - 1);
    } else {
        frames = render(d, d->per_read);
        if (d->decode_pcm16) {
            mode = d->format.channels == 1 ? SM1_MONO16 : SM1_PACKED16;
            width = 2;
        } else {
            width = 4;
            mode = SM1_WIDE + d->shift;
            if (planar_packet(d))
                mode = (d->format.channels == 1 ? SM1_SINGLE : SM1_PLANAR) + d->shift;
            if (d->shift && d->dither)
                mode |= SM1_DITHER;
        }
    }
    if (!frames)
        return 0;
    uint32_t samples = frames * 2;
    uint32_t seed = d->noise;
    packet[0] = (uint8_t)(samples >> 8);
    packet[1] = (uint8_t)samples;
    packet[2] = (uint8_t)mode;
    packet[3] = fir_flags;
    packet[4] = (uint8_t)(seed >> 8);
    packet[5] = (uint8_t)seed;
    packet[6] = (uint8_t)(seed >> 24);
    packet[7] = (uint8_t)(seed >> 16);
    if (raw_order || (mode & SM1_DITHER) || (d->sm1_fir && d->dither))
        d->noise = sm1_advance_noise(seed, 2 * samples);
    uint32_t inputs = d->sm1_fir ? src_frames * 2u : samples;
    *bytes = SM1_HEADER + (mode == SM1_MONO16 || mode >= SM1_SINGLE ? frames : inputs) * width;
    *out = packet;
    return frames;
}

static int make_packet(struct decoder *d, uint32_t *bytes, void **data, uint32_t *ms,
                       uint32_t *flags)
{
    *bytes = *flags = 0;
    *data = 0;
    *ms = d->last_ms;
    apply_seek(d);
    if (d->ended)
        return 0;
    startup_check_queue();
    uint32_t started = startup_measuring ? Clock_GetMicroseconds() : 0;
    int first_packet = !d->fetched;
    uint32_t frames = 0;
    uint8_t *packet = 0;
    if (d->native) {
        struct codec_packet_source source = {
            d, native_source_fetch, native_source_release, &d->target, d->per_read, d->noise,
        };
        uint64_t first = d->position;
        int result = d->native->packet(d->state, &source, &packet, bytes, &first, &frames);
        if (frames && !result) {
            d->position = first;
            if (d->dither)
                d->noise = sm1_advance_noise(d->noise, 4 * frames);
        } else {
            frames = 0;
        }
    } else {
        frames = make_pcm_packet(d, bytes, &packet);
    }
    if (startup_measuring)
        startup_prepared(frames, Clock_GetMicroseconds() - started);
    if (!frames) {
        d->ended = 1;
        return 0;
    }
    if (first_packet)
        startup_packet(frames, d->native != 0);
    *ms = d->last_ms = (uint32_t)(d->position * 1000 / (d->format.rate >> d->rate.stages));
    d->position += frames;
    *data = packet;
    if (d->mark_seek)
        *flags |= StreamFrameFlags_AfterSeek;
    d->mark_seek = 0;
    return 0;
}

static int native_fetch(void *controller, uint32_t id, uint32_t track, uint32_t unused,
                        uint32_t *bytes, void **data, uint32_t *ms, uint32_t *flags)
{
    (void)controller;
    (void)track;
    (void)unused;
    uint32_t irq = rv_irq_save();
    if (!decoder_sm1_stream(id) || fetching) {
        rv_irq_restore(irq);
        return -1;
    }
    fetching = 1;
    rv_irq_restore(irq);
    int result = make_packet(&live, bytes, data, ms, flags);
    irq = rv_irq_save();
    synthetic_id = id;
    fetching = 0;
    rv_irq_restore(irq);
    return result;
}

static int native_release(void *controller, uint32_t id, uint32_t track, uint32_t bytes)
{
    (void)controller;
    (void)track;
    (void)bytes;
    /* The source cache frame was released as soon as its samples were copied. */
    if (synthetic_id == id)
        synthetic_id = UINT32_MAX;
    return 0;
}

uint32_t decoder_sm1_controller(const void *next)
{
    static const void *const methods[] = {[7] = native_fetch, [8] = native_release};
    static const void *const *const proxy = methods;
    uint32_t lr = rv_hook_added(next);
    uint32_t id = *(const volatile uint32_t *)(ADDR_MeCCADecoder_instance + MeCCADecoder_stream_id);
    if ((lr == (SITE_MeCCADecoder_StreamControllerFirst_call + 4) && decoder_sm1_stream(id)) ||
        (lr == (SITE_MeCCADecoder_StreamControllerSecond_call + 4) && id != UINT32_MAX && id == synthetic_id))
        return (uint32_t)(uintptr_t)&proxy;
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

static void retire_native(void)
{
    uint32_t irq = rv_irq_save();
    native_id = UINT32_MAX;
    rv_irq_restore(irq);
    while (fetching)
        Scheduler_YieldOrDelay(1);
    stop_codec(&live);
}

uint32_t decoder_on_select(uint32_t slot, uint32_t format, const void *hook)
{
    if (native_id != UINT32_MAX)
        retire_native();
    startup_select(Audio_CurrentStreamId);

    int configured = configure_source(&live, (const uint8_t *)format);
    if (configured == 0) {
        startup_format(0, 0, 0);
        return rv_hook_next(hook, slot, format, 0, 0, 0, 0);
    }
    if (configured < 0)
        return (uint32_t)-1;
    startup_format(live.format.rate, live.format.bits, live.format.rate >> live.rate.stages);

    uint32_t native[AudioDecodeFormat_bytes / sizeof(uint32_t)] = {0};
    memcpy(native, (const void *)format, AudioDecodeFormat_alac_config);
    uint8_t *fields = (uint8_t *)native;
    native[AudioDecodeFormat_codec / 4] = MediaTrackCodec_ALAC;
    raw_order = stream_pcm_order(live.stream_id);
    if (!live.native) {
        uint32_t cap = live.sm1_fir      ? SM1_FIR_FRAMES
                     : raw_order         ? SM1_FRAMES
                     : live.decode_pcm16 ? SM1_FRAMES
                                         : SM1_WIDE_FRAMES;
        if (live.per_read > cap)
            live.per_read = cap;
    }
    native[AudioDecodeFormat_frames_per_read / 4] = live.per_read;
    fields[AudioDecodeFormat_alac_bit_depth] = 16;
    fields[AudioDecodeFormat_alac_pb] = 40;
    fields[AudioDecodeFormat_alac_mb] = 10;
    fields[AudioDecodeFormat_alac_kb] = 14;
    native_id = live.stream_id;
    uint32_t result = rv_hook_next(hook, slot, (uint32_t)native, 0, 0, 0, 0);
    if (result)
        retire_native();
    return result;
}

void decoder_release(const struct codec *codec)
{
    if (native_id != UINT32_MAX && (!codec || codec == live.codec))
        retire_native();
}
