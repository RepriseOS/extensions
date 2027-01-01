/* SPDX-License-Identifier: GPL-3.0-only */

/* The library's media parser. MediaStream_Open stores it at
 * MediaStream_parser, and Apple calls it through the MediaParser vtable
 * only. The file is Apple's MediaFile, opened before the codec reads the
 * header. read_samples runs on StreamCacheReadTask: it reads the file into
 * the block and the codec's framer cuts it into chunks. The chunks reach the
 * library's decoder on the decode task through Apple's stream cache.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/vwav.c and
 * payload/codecs/pcm.c (fca3a74) by morgenman. */

#include "block.h"
#include "codec.h"
#include "decode.h"
#include "osos-2.0.5.h"
#include "rate.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_system.h"
#include "sm1.h"
#include "startup.h"
#include "stream.h"

enum {
    CACHE_LINE_BYTES = 32,
    CACHE_BYTES = 4096, /* a codec's open and seek read the file in aligned blocks */
    RELEASE_WAIT_MS = 2000,
    RELEASE_STEP_MS = 20,
    OPENING_STEP_MS = 5,
    SILENCE_RATE = 44100,
    SILENCE_FRAMES = 45, /* the placeholder's length: 1 ms */
    /* The short first block holds about this much audio: enough for block 1's
     * background read without stalling start/skip for 50-120 ms. */
    FIRST_BLOCK_MS = 200,
    FIRST_BLOCK_MIN = 16384,
};

/* The framer's state. A side that moves it from OPEN to CLOSING under the
 * interrupt lock closes the framer: Apple's close or delete, or
 * stream_release. */
enum { FRAMER_OPEN, FRAMER_CLOSING, FRAMER_CLOSED };
#define STREAM_ID_NONE UINT32_MAX

struct codec_stream {
    const void *const *vtable; /* the MediaParser vtable; Apple calls through it */
    struct codec_stream *next;
    const struct codec *volatile codec; /* NULL once the framer has closed */
    uint32_t file[MediaFile_bytes / sizeof(uint32_t)]; /* Apple's MediaFile on the file */
    uint8_t file_made, short_read, buffered_retry;
    uint8_t silent; /* the placeholder */
    uint8_t pcm;    /* holds the decoder's sm1_pcm */
    uint32_t id;    /* Apple's stream id after the OpenStream call; STREAM_ID_NONE before */
    const struct codec_input *from; /* the caller's file for codec_inspect; no `file` then */
    struct codec_format format;
    uint8_t pcm_order; /* raw 24-bit PCM: 1 big endian, 2 little endian */
    uint8_t stages; /* halvings to CODEC_RATE_MAX */
    struct block_input input;
    /* The seek the parser last positioned to, for the decoder: the frame of
     * the first chunk read next and the frame it delivers first. Under the
     * interrupt lock. */
    uint64_t start, target;
    uint8_t seeked;
    /* busy: a read is in the framer; held: the decoder's start reads the
     * framer's state. All under the interrupt lock. */
    volatile uint8_t busy, held, framer;
    uint64_t cache_offset;
    uint32_t cache_bytes;
    uint8_t cache_storage[CACHE_BYTES + CACHE_LINE_BYTES - 1]; /* last: a stream without a file is allocated up to here */
};

rv_extension_handle codec_self;
static struct codec_stream *live;
/* The parser inside its MediaStream_Open: the factory filter handed it
 * over, and Apple's block reservation follows. */
static struct codec_stream *volatile opening;
static const void *const vtable[MediaParser_vtable_bytes / sizeof(void *)];

static void link(struct codec_stream *stream)
{
    uint32_t state = rv_irq_save();
    stream->next = live;
    live = stream;
    rv_irq_restore(state);
}

static void unlink(struct codec_stream *stream)
{
    uint32_t state = rv_irq_save();
    for (struct codec_stream **at = &live; *at; at = &(*at)->next) {
        if (*at == stream) {
            *at = stream->next;
            break;
        }
    }
    rv_irq_restore(state);
}

static void close_file(struct codec_stream *stream)
{
    if (!stream->file_made)
        return;
    stream->file_made = 0;
    MediaFile_Close(stream->file);
    MediaFile_Destroy(stream->file);
}

/* The second half of a close, by the side that claimed it. */
static void finish_close(struct codec_stream *stream)
{
    if (stream->codec && stream->input.state)
        stream->codec->framer.close(stream->input.state);
    stream->input.state = 0;
    stream->codec = 0;
    stream->framer = FRAMER_CLOSED;
}

/* Closes the framer once a read in it has ended, or waits while another
 * side closes it. */
static void close_framer(struct codec_stream *stream)
{
    uint32_t state = rv_irq_save();
    int mine = stream->framer == FRAMER_OPEN;
    if (mine)
        stream->framer = FRAMER_CLOSING;
    rv_irq_restore(state);
    while (mine && (stream->busy || stream->held))
        rv_task_sleep(RELEASE_STEP_MS);
    if (mine)
        finish_close(stream);
    while (stream->framer == FRAMER_CLOSING)
        rv_task_sleep(RELEASE_STEP_MS);
}

/* Marks a read in the framer; 0 once the framer has closed. */
static int enter(struct codec_stream *stream)
{
    uint32_t state = rv_irq_save();
    int open = stream->framer == FRAMER_OPEN;
    stream->busy = (uint8_t)open;
    rv_irq_restore(state);
    return open;
}

/* ---- the file ---- */

static uint32_t read_raw(void *context, uint64_t offset, void *buffer, uint32_t bytes)
{
    struct codec_stream *stream = context;
    if (MediaFile_Seek(stream->file, 0, (int64_t)offset, FileSeek_Start))
        return 0;
    return MediaFile_Read(stream->file, buffer, bytes, MediaFileRead_Raw);
}

/* OSOS read-ahead DMA can leave the final cache line stale on an unaligned destination. */
static uint8_t *cache_data(struct codec_stream *stream)
{
    uintptr_t mask = CACHE_LINE_BYTES - 1;
    return (uint8_t *)(((uintptr_t)stream->cache_storage + mask) & ~mask);
}

/* Sub-sector requests on the retry use the native file's buffered read path. */
static uint32_t read_open_cache(struct codec_stream *stream, uint64_t block, uint32_t wanted)
{
    uint8_t *data = cache_data(stream);
    if (!stream->buffered_retry)
        return read_raw(stream, block, data, wanted);
    if (MediaFile_Seek(stream->file, 0, (int64_t)block, FileSeek_Start))
        return 0;
    uint32_t done = 0;
    while (done < wanted) {
        uint32_t count = wanted - done;
        if (count > 256)
            count = 256;
        uint32_t got = MediaFile_Read(stream->file, data + done, count, MediaFileRead_Raw);
        done += got;
        if (got != count)
            break;
    }
    return done;
}

static int fill_cache(struct codec_stream *stream, uint64_t block)
{
    if (stream->cache_bytes && stream->cache_offset == block)
        return 1;
    uint64_t remaining = stream->input.size - block;
    uint32_t wanted = remaining < CACHE_BYTES ? (uint32_t)remaining : CACHE_BYTES;
    stream->cache_bytes = read_open_cache(stream, block, wanted);
    if (stream->cache_bytes < wanted)
        stream->short_read = 1;
    stream->cache_offset = block;
    return stream->cache_bytes != 0;
}

uint32_t codec_read(struct codec_stream *stream, uint64_t offset, void *buffer, uint32_t bytes)
{
    uint8_t *to = buffer;
    uint32_t done = 0;
    if (offset >= stream->input.size)
        return 0;
    if (bytes > stream->input.size - offset)
        bytes = (uint32_t)(stream->input.size - offset);
    if (stream->from) {
        done = stream->from->read(stream->from->context, offset, buffer, bytes);
        if (done < bytes)
            stream->short_read = 1;
        return done;
    }
    while (done < bytes) {
        uint64_t at = offset + done;
        uint64_t block = at & ~(uint64_t)(CACHE_BYTES - 1);
        if (!fill_cache(stream, block))
            break;
        uint32_t skip = (uint32_t)(at - block);
        if (skip >= stream->cache_bytes)
            break;
        uint32_t take = stream->cache_bytes - skip;
        if (take > bytes - done)
            take = bytes - done;
        memcpy(to + done, cache_data(stream) + skip, take);
        done += take;
    }
    return done;
}

uint64_t codec_file_size(struct codec_stream *stream)
{
    return stream->input.size;
}

/* ---- the MediaParser methods ---- */

static void *parser_destroy(struct codec_stream *stream)
{
    if (!stream->silent)
        close_framer(stream);
    close_file(stream);
    return stream;
}

/* MediaStream_Destroy, on whichever task drops the stream. */
static void parser_delete(struct codec_stream *stream)
{
    if (opening == stream)
        opening = 0;
    parser_destroy(stream);
    if (stream->pcm)
        sm1_pcm_release();
    unlink(stream);
    rv_free(codec_self, stream);
}

void stream_finish_probe(struct codec_stream *stream, struct codec_format *out)
{
    *out = stream->format;
    parser_delete(stream);
}

/* On the stream's first Fill. The file opened with the stream. The read
 * pass can reach the stream before MediaStream_Open has reserved its
 * blocks; the first Fill then waits here. */
static int parser_open(struct codec_stream *stream, const char *path)
{
    (void)path;
    while (opening == stream)
        rv_task_sleep(OPENING_STEP_MS);
    return stream->silent || stream->framer == FRAMER_OPEN ? MediaParserResult_Ok
                                                           : MediaParserResult_Failed;
}

/* Positions the framer before the target by the decoder's pre-roll and the
 * halver's lead, and records the target for the decoder. The next block is
 * short. */
static int parser_seek_to_time(struct codec_stream *stream, uint32_t ms)
{
    if (stream->silent)
        return MediaParserResult_Ok;
    if (stream->framer != FRAMER_OPEN || !enter(stream))
        return MediaParserResult_Failed;
    const struct codec_format *f = &stream->format;
    uint64_t target = (uint64_t)ms * f->rate / 1000, offset, start;
    uint64_t lead = f->preroll + rate_lead(stream->stages);
    int result = MediaParserResult_Failed;
    if (target < f->frames &&
        !stream->codec->framer.seek(stream->input.state, target > lead ? target - lead : 0,
                                    &offset, &start)) {
        stream->input.position = offset;
        stream->input.frame = start;
        stream->input.first = 1;
        uint32_t state = rv_irq_save();
        stream->start = start;
        stream->target = target;
        stream->seeked = 1;
        rv_irq_restore(state);
        result = MediaParserResult_Ok;
    }
    stream->busy = 0;
    return result;
}

static int parser_read_samples(struct codec_stream *stream, uint8_t *block, uint32_t bytes,
                               uint32_t flag, const volatile uint8_t *stop)
{
    if (flag) {
        parser_destroy(stream);
        return MediaParserResult_Failed;
    }
    if (stream->silent) {
        block_fill_silence(block, bytes, SILENCE_FRAMES, SILENCE_RATE);
        return MediaParserResult_Ended;
    }
    if (!enter(stream))
        return MediaParserResult_Failed;
    int first = stream->input.first;
    uint32_t refill = stream->input.refill_groups;
    if (first) {
        startup_trace(STARTUP_READ_BEGIN, stream->id);
        startup_trace(STARTUP_READ_OFFSET, (uint32_t)stream->input.position);
    }
    uint32_t started = rv_clock_us();
    int result = block_fill(&stream->input, block, bytes, stop);
    uint32_t elapsed = rv_clock_us() - started;
    if (first)
        startup_trace(STARTUP_READ_END, stream->id);
    if (result == MediaParserResult_Stopped)
        startup_trace(STARTUP_STOPPED_US, elapsed);
    else if (!first && (refill || elapsed >= 100000))
        startup_trace(refill ? STARTUP_REFILL_US : STARTUP_SLOW_FILL_US, elapsed);
    stream->busy = 0;
    return result;
}

/* Writes the fields WAVParser_GetInfo writes and clears nothing else. The
 * rate is the one the decoder delivers, after the halvings; the bitrate is
 * the file's own. */
static int parser_get_info(struct codec_stream *stream, uint8_t *info)
{
    uint8_t *track = info + MediaStreamInfo_tracks;
    const struct codec_format *f = &stream->format;
    uint32_t rate = f->rate >> stream->stages, duration;
    uint64_t frames = rate_frames(stream->stages, f->frames);
    uint32_t bitrate, per_read;
    if (stream->silent) {
        rate = SILENCE_RATE;
        frames = SILENCE_FRAMES;
        bitrate = SILENCE_RATE * 4 * 8;
        per_read = SILENCE_FRAMES;
    } else {
        bitrate = (uint32_t)(stream->input.size * 8 * f->rate / f->frames);
        per_read = (uint32_t)rate_frames(stream->stages, f->chunk_frames_max);
        if (per_read > STREAM_OUTPUT_FRAMES_MAX)
            per_read = STREAM_OUTPUT_FRAMES_MAX;
    }
    duration = (uint32_t)(frames * 1000 / rate);
    *(uint32_t *)(void *)(info + MediaStreamInfo_track_count) = 1;
    *(uint32_t *)(void *)(info + MediaStreamInfo_duration_ms) = duration;
    track[MediaTrackInfo_kind] = MediaTrackKind_Audio;
    /* The decoder filter keys on the stream, so the codec only has to pass
     * Apple's start: WAV, which it takes for 16-bit audio. */
    track[MediaTrackInfo_codec] = MediaTrackCodec_WAV;
    *(uint32_t *)(void *)(track + MediaTrackInfo_bitrate) = bitrate;
    *(uint32_t *)(void *)(track + MediaTrackInfo_bits) = 16;
    *(uint32_t *)(void *)(track + MediaTrackInfo_channels) = 2; /* MeCCA mode 3 outputs stereo, including expanded mono. */
    *(uint32_t *)(void *)(track + MediaTrackInfo_sample_rate) = rate;
    *(uint32_t *)(void *)(track + MediaTrackInfo_frames_per_read) = per_read;
    track[MediaTrackInfo_crypto_slot] = 0;
    return MediaParserResult_Ok;
}

static int parser_set_options(void)
{
    return MediaParserResult_Ok;
}

static int parser_close(struct codec_stream *stream)
{
    parser_destroy(stream);
    return MediaParserResult_Ok;
}

/* The WAV parser answers 3 to these. */
static int parser_unsupported(void)
{
    return MediaParserResult_Failed;
}

#define METHOD(offset) [(offset) / sizeof(void *)]

/* MediaParser_index_value_method stays NULL, as in every parser but MP4's. */
static const void *const vtable[MediaParser_vtable_bytes / sizeof(void *)] = {
    METHOD(MediaParser_destroy_method) = (const void *)parser_destroy,
    METHOD(MediaParser_delete_method) = (const void *)parser_delete,
    METHOD(MediaParser_open_method) = (const void *)parser_open,
    METHOD(MediaParser_seek_to_time_method) = (const void *)parser_seek_to_time,
    METHOD(MediaParser_read_samples_method) = (const void *)parser_read_samples,
    METHOD(MediaParser_get_info_method) = (const void *)parser_get_info,
    METHOD(MediaParser_set_options_method) = (const void *)parser_set_options,
    METHOD(MediaParser_query_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_close_method) = (const void *)parser_close,
    METHOD(MediaParser_read_mode_block_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_find_index_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_mode_position_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_set_mode_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_seek_index_method) = (const void *)parser_unsupported,
    METHOD(MediaParser_get_value_method) = (const void *)parser_unsupported,
};

/* ---- opening and closing ---- */

struct codec_stream *stream_create(const char *path, const struct codec_input *from)
{
    struct codec_stream *stream =
        rv_alloc(codec_self, from ? offsetof(struct codec_stream, cache_storage) : sizeof *stream);
    if (!stream)
        return 0;
    stream->vtable = vtable;
    stream->id = STREAM_ID_NONE;
    stream->framer = FRAMER_CLOSED;
    if (from) {
        stream->from = from;
        stream->input.size = from->size;
        return stream;
    }
    MediaFile_Construct(stream->file, path, WAVParser_FileBufferBytes, 0);
    stream->file_made = 1;
    if (MediaFile_Open(stream->file)) {
        stream_free(stream);
        return 0;
    }
    stream->input.read = read_raw;
    stream->input.context = stream;
    stream->input.size = MediaFile_GetSize(stream->file);
    return stream;
}

void stream_free(struct codec_stream *stream)
{
    close_file(stream);
    rv_free(codec_self, stream);
}

/* The placeholder reads no file and ends before the cache storage. */
struct codec_stream *stream_create_silent(void)
{
    struct codec_stream *stream = rv_alloc(codec_self, offsetof(struct codec_stream, cache_storage));
    if (!stream)
        return 0;
    stream->vtable = vtable;
    stream->id = STREAM_ID_NONE;
    stream->silent = 1;
    stream->framer = FRAMER_CLOSED;
    link(stream);
    return stream;
}

enum codec_open_result stream_start(struct codec_stream *stream, const struct codec *codec,
                                    int buffered_retry)
{
    stream->buffered_retry = buffered_retry;
    struct codec_format f = {0};
    void *state = 0;
    stream->short_read = 0;
    enum codec_open_result result = codec->framer.open(stream, &f, &state);
    stream->buffered_retry = 0;
    /* open_codec retries once on a fresh buffered handle. An incomplete
     * header on either attempt cannot prove the track is unplayable. */
    if (result != CODEC_OPEN_STARTED && stream->short_read)
        return CODEC_OPEN_RETRY;
    if (result != CODEC_OPEN_STARTED)
        return result;
    int stages = rate_stages(f.rate);
    if (stages < 0 || f.rate < CODEC_RATE_MIN || !f.channels || f.channels > CODEC_PLANES ||
        f.depth < 16 || f.depth > 30 || !f.frames || !f.chunk_frames_max) {
        codec->framer.close(state);
        return CODEC_OPEN_REFUSED;
    }
    stream->format = f;
    stream->stages = (uint8_t)stages;
    stream->input.framer = &codec->framer;
    stream->input.state = state;
    stream->input.rate = f.rate;
    stream->input.position = 0;
    stream->input.frame = 0;
    stream->input.first = 1;
    uint64_t first = stream->input.size * f.rate / f.frames * FIRST_BLOCK_MS / 1000;
    stream->input.first_bytes = first < FIRST_BLOCK_MIN            ? FIRST_BLOCK_MIN
                                : first > MP3Parser_FirstBlockBytes ? MP3Parser_FirstBlockBytes
                                                                    : (uint32_t)first;
    stream->seeked = 0;
    stream->codec = codec;
    stream->framer = FRAMER_OPEN;
    link(stream);
    return CODEC_OPEN_STARTED;
}

int stream_prepare(struct codec_stream *stream)
{
    if (!decoder_plays_pcm(stream->codec, &stream->format))
        return 1;
    stream->pcm = sm1_pcm_hold() != 0;
    return stream->pcm;
}

void stream_opening(struct codec_stream *stream)
{
    opening = stream;
}

void stream_opened(struct codec_stream *stream, uint32_t id)
{
    if (!stream)
        return;
    stream->id = id;
    if (opening == stream)
        opening = 0;
}

void stream_discard(struct codec_stream *stream)
{
    parser_delete(stream);
}

uint32_t stream_reservation(const void *parser)
{
    uint32_t state = rv_irq_save();
    for (struct codec_stream *stream = live; stream; stream = stream->next) {
        if (stream == parser) {
            uint32_t bytes = (uint32_t)stream->input.size;
            int silent = stream->silent;
            rv_irq_restore(state);
            return silent ? 1 : block_reservation(bytes);
        }
    }
    rv_irq_restore(state);
    return 0;
}

void codec_sm1_pcm24(struct codec_stream *stream, int big_endian)
{
    stream->pcm_order = big_endian ? 1 : 2;
}

int stream_pcm_order(uint32_t id)
{
    int order = 0;
    uint32_t irq = rv_irq_save();
    for (struct codec_stream *s = live; s; s = s->next)
        if (s->id == id && id != STREAM_ID_NONE && s->framer == FRAMER_OPEN) {
            order = s->pcm_order;
            break;
        }
    rv_irq_restore(irq);
    return order;
}

int stream_lookup(uint32_t id, const struct codec **codec, struct codec_format *format,
                  const void **framer)
{
    int found = 0;
    uint32_t state = rv_irq_save();
    for (struct codec_stream *stream = live; stream && !found; stream = stream->next) {
        if (stream->id == id && id != STREAM_ID_NONE && stream->codec &&
            stream->framer == FRAMER_OPEN) {
            *codec = stream->codec;
            *format = stream->format;
            if (framer) {
                *framer = stream->input.state;
                stream->held = 1;
            }
            found = 1;
        }
    }
    rv_irq_restore(state);
    return found;
}

void stream_unhold(uint32_t id)
{
    uint32_t state = rv_irq_save();
    for (struct codec_stream *stream = live; stream; stream = stream->next)
        if (stream->id == id)
            stream->held = 0;
    rv_irq_restore(state);
}

int stream_take_seek(uint32_t id, uint64_t *start, uint64_t *target)
{
    int taken = 0;
    uint32_t state = rv_irq_save();
    for (struct codec_stream *stream = live; stream && !taken; stream = stream->next) {
        if (stream->id == id && stream->seeked) {
            *start = stream->start;
            *target = stream->target;
            stream->seeked = 0;
            taken = 1;
        }
    }
    rv_irq_restore(state);
    return taken;
}

/* A stream whose framer belongs to `codec`, or any stream for NULL. */
static int holds(const struct codec *codec)
{
    int found = 0;
    uint32_t state = rv_irq_save();
    for (struct codec_stream *stream = live; stream && !found; stream = stream->next)
        found = !codec || stream->codec == codec;
    rv_irq_restore(state);
    return found;
}

/* Stops playback while a stream `holds` and waits up to RELEASE_WAIT_MS
 * for Apple to close them. */
static void stop_streams(const struct codec *codec)
{
    if (!holds(codec))
        return;
    rv_player_stop();
    for (uint32_t waited = 0; holds(codec) && waited < RELEASE_WAIT_MS;
         waited += RELEASE_STEP_MS)
        rv_task_sleep(RELEASE_STEP_MS);
}

void stream_release(const struct codec *codec)
{
    stop_streams(codec);
    /* A stream Apple holds loses its framer: its reads fail from then on,
     * and nothing it calls lies in the code about to unload. A read in the
     * framer or a close on another task always ends, so this waits for it. */
    for (;;) {
        struct codec_stream *claimed = 0;
        int waiting = 0;
        uint32_t state = rv_irq_save();
        for (struct codec_stream *stream = live; stream && !claimed; stream = stream->next) {
            if (stream->codec != codec)
                continue;
            if (stream->busy || stream->held || stream->framer != FRAMER_OPEN) {
                waiting = 1;
                continue;
            }
            stream->framer = FRAMER_CLOSING;
            claimed = stream;
        }
        rv_irq_restore(state);
        if (claimed)
            finish_close(claimed);
        else if (waiting)
            rv_task_sleep(RELEASE_STEP_MS);
        else
            return;
    }
}

void stream_release_all(void)
{
    stop_streams(0);
    if (holds(0))
        rv_log("codec: a parser outlives the library");
}
