/* SPDX-License-Identifier: GPL-3.0-only */

/* The codec library binds the player's sites for every format extension. The
 * extensions hand it their codecs with codec_bind and bind no player sites
 * of their own. */

#include "codec.h"
#include "decode.h"
#include "sm1.h"
#include "startup.h"
#include "rv_audio.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_system.h"
#include "rv_ui.h"
#include "stream.h"

extern rv_extension_handle codec_self;

enum {
    /* Apple's own entries write each value at the codec dict's indent plus one. */
    CODEC_INDENT = 2,
    VALUE_INDENT = 3,
    WAIT_STEP_MS = 20,
    /* Failed starts in a row that move on at once. After them the filter
     * posts nothing, so a list of files that all fail cannot spin. */
    FAILED_STARTS_MAX = 3,
};

static const struct codec *volatile bound[CODEC_BOUND_MAX];
static codec_pcm16_decoder packed_decoders[CODEC_BOUND_MAX];
static codec_interleaved_decoder wide_decoders[CODEC_BOUND_MAX];
static const struct codec_sm1_decoder *native_decoders[CODEC_BOUND_MAX];
static codec_tag_reader tag_readers[CODEC_BOUND_MAX];
/* Hook calls running codec code, which codec_unbind waits out. */
static volatile uint32_t users;
/* The parser the OpenStream filter opened for `path`, until the factory
 * filter of that stream takes it. Under the interrupt lock. */
static struct {
    const char *path;
    struct codec_stream *parser;
} handoff;
static uint8_t failed_starts;

static void use(void)
{
    uint32_t state = rv_irq_save();
    users++;
    rv_irq_restore(state);
}

static void done(void)
{
    uint32_t state = rv_irq_save();
    users--;
    rv_irq_restore(state);
}

static void bind_decoder(const struct codec *codec, codec_pcm16_decoder pcm16,
                         codec_interleaved_decoder wide, const struct codec_sm1_decoder *sm1)
{
    int placed = 0;
    uint32_t state = rv_irq_save();
    for (int i = 0; i < CODEC_BOUND_MAX && !placed; i++) {
        if (!bound[i]) {
            packed_decoders[i] = pcm16;
            wide_decoders[i] = wide;
            native_decoders[i] = sm1;
            bound[i] = codec;
            placed = 1;
        }
    }
    rv_irq_restore(state);
    if (!placed)
        rv_log("codec: no room to bind a codec");
}

static void bind_pcm16(const struct codec *codec, codec_pcm16_decoder pcm16)
{
    bind_decoder(codec, pcm16, 0, 0);
}

void codec_bind_interleaved(const struct codec *codec, codec_pcm16_decoder pcm16,
                            codec_interleaved_decoder wide)
{
    bind_decoder(codec, pcm16, wide, 0);
}

void codec_bind_sm1(const struct codec *codec, const struct codec_sm1_decoder *decoder)
{
    bind_decoder(codec, 0, 0, decoder);
}

const struct codec_sm1_decoder *codec_sm1_for(const struct codec *codec)
{
    const struct codec_sm1_decoder *result = 0;
    uint32_t irq = rv_irq_save();
    for (unsigned i = 0; i < CODEC_BOUND_MAX; ++i)
        if (bound[i] == codec) {
            result = native_decoders[i];
            break;
        }
    rv_irq_restore(irq);
    return result;
}

void codec_bind(const struct codec *codec)
{
    bind_pcm16(codec, 0);
}

codec_pcm16_decoder decoder_pcm16_for(const struct codec *codec)
{
    codec_pcm16_decoder decode = 0;
    uint32_t state = rv_irq_save();
    for (int i = 0; i < CODEC_BOUND_MAX; i++) {
        if (bound[i] == codec) {
            decode = packed_decoders[i];
            break;
        }
    }
    rv_irq_restore(state);
    return decode;
}

codec_interleaved_decoder decoder_interleaved_for(const struct codec *codec)
{
    codec_interleaved_decoder decode = 0;
    uint32_t state = rv_irq_save();
    for (int i = 0; i < CODEC_BOUND_MAX; i++)
        if (bound[i] == codec) {
            decode = wide_decoders[i];
            break;
        }
    rv_irq_restore(state);
    return decode;
}

void codec_unbind(const struct codec *codec)
{
    uint32_t state = rv_irq_save();
    for (int i = 0; i < CODEC_BOUND_MAX; i++)
        if (bound[i] == codec) {
            bound[i] = 0;
            packed_decoders[i] = 0;
            wide_decoders[i] = 0;
            native_decoders[i] = 0;
            tag_readers[i] = 0;
        }
    rv_irq_restore(state);
    while (users)
        rv_task_sleep(WAIT_STEP_MS);
    stream_release(codec);
    decoder_release(codec);
}

static int claimed(const char *path)
{
    int found = 0;
    use();
    for (int i = 0; i < CODEC_BOUND_MAX && !found; i++) {
        const struct codec *codec = bound[i];
        found = codec && codec->claims(path);
    }
    done();
    return found;
}

/* The record of the track TrackLoader_OpenUpcoming is opening. */
static uint8_t *upcoming_record(void)
{
    uint8_t *loader = *(uint8_t **)(MeCCAPlayer_state + MeCCAPlayerState_track_loader);
    uint8_t *source = loader ? *(uint8_t **)(loader + TrackLoader_source) : 0;
    return source ? *(uint8_t **)(source + MediaPlaybackSource_item + MediaItem_record) : 0;
}

/* Runs the open of each codec that claims `path` until one answers for it.
 * CODEC_OPEN_APPLE also when memory runs out. */
static enum codec_open_result open_codec(const char *path, const struct codec_input *from,
                                         struct codec_stream **parser)
{
    struct codec_stream *stream = 0;
    enum codec_open_result result = CODEC_OPEN_APPLE;
    for (int i = 0; i < CODEC_BOUND_MAX && result == CODEC_OPEN_APPLE; i++) {
        const struct codec *codec = bound[i];
        if (!codec || !codec->claims(path))
            continue;
        if (!stream && !(stream = stream_create(path, from)))
            break;
        result = stream_start(stream, codec, 0);
        if (result == CODEC_OPEN_RETRY && !from) {
            stream_free(stream);
            stream = stream_create(path, 0);
            if (stream)
                result = stream_start(stream, codec, 1);
        }
    }
    if (result == CODEC_OPEN_STARTED)
        *parser = stream;
    else if (stream)
        stream_free(stream);
    return result;
}

enum codec_open_result codec_inspect(const char *path, const struct codec_input *input,
                                     struct codec_format *out)
{
    struct codec_stream *stream;
    use();
    enum codec_open_result result = open_codec(path, input, &stream);
    if (result == CODEC_OPEN_STARTED)
        stream_finish_probe(stream, out);
    done();
    return result;
}

void codec_bind_tags(const struct codec *codec, codec_tag_reader reader)
{
    uint32_t state = rv_irq_save();
    for (int i = 0; i < CODEC_BOUND_MAX; i++)
        if (bound[i] == codec)
            tag_readers[i] = reader;
    rv_irq_restore(state);
}

int codec_read_tags(const char *path, const struct codec_input *input,
                    const struct codec_tag_sink *sink)
{
    int result = 0;
    use();
    for (int i = 0; i < CODEC_BOUND_MAX && !result; i++) {
        const struct codec *codec = bound[i];
        codec_tag_reader reader = tag_readers[i];
        if (!codec || !reader || !codec->claims(path))
            continue;
        struct codec_stream *stream = stream_create(path, input);
        if (!stream)
            result = -1;
        else {
            result = reader(stream, sink) ? 1 : -1;
            stream_free(stream);
        }
    }
    done();
    return result;
}

int codec_probe(const char *path, struct codec_format *out)
{
    if (!out)
        return claimed(path);

    return codec_inspect(path, 0, out) == CODEC_OPEN_STARTED;
}

/* (factory, path, out_parser): hands over the parser the OpenStream filter
 * opened for this path. The stream's slot is already visible to the read
 * pass with no parser, so nothing here may wait. */
static uint32_t on_create(uint32_t factory, uint32_t path, uint32_t out_parser, const void *hook)
{
    /* The paths compare with interrupts on; the claim checks that the
     * handoff still holds the same parser. */
    uint32_t state = rv_irq_save();
    struct codec_stream *parser = handoff.parser;
    const char *want = handoff.path;
    rv_irq_restore(state);
    if (parser && !strcmp(want, (const char *)path)) {
        state = rv_irq_save();
        if (handoff.parser == parser) {
            handoff.parser = 0;
            stream_opening(parser);
        } else {
            parser = 0;
        }
        rv_irq_restore(state);
    } else {
        parser = 0;
    }
    if (!parser)
        return rv_hook_next(hook, factory, path, out_parser, 0, 0, 0);
    *(void **)out_parser = parser;
    return 0;
}

static uint32_t on_upcoming(uint32_t engine, uint32_t path, uint32_t out_id, uint32_t params,
                            const void *hook)
{
    if (!claimed((const char *)path))
        return rv_hook_next(hook, engine, path, out_id, params, 0, 0);
    startup_trace(STARTUP_OPEN_BEGIN, 0);
    uint8_t *record = upcoming_record();
    struct codec_stream *parser = 0;
    int unplayable = record && record[MediaRecord_flags_8f] & MediaRecordFlags8F_Unplayable;
    use();
    int status = unplayable ? -1 : (int)open_codec((const char *)path, 0, &parser);
    if (parser && !stream_prepare(parser)) {
        stream_discard(parser);
        parser = 0;
        status = CODEC_OPEN_APPLE; /* as open_codec without memory */
    }
    if (status == CODEC_OPEN_REFUSED) {
        if (record)
            record[MediaRecord_flags_8f] |= MediaRecordFlags8F_Unplayable;
        unplayable = 1;
    }
    if ((unplayable || status == CODEC_OPEN_RETRY) &&
        !(parser = record ? stream_create_silent() : 0)) {
        startup_trace(STARTUP_OPEN_END, UINT32_MAX);
        done();
        return MediaStreamOpen_Failed;
    }
    uint32_t state = rv_irq_save();
    handoff.path = (const char *)path;
    handoff.parser = parser;
    rv_irq_restore(state);
    uint32_t result = rv_hook_next(hook, engine, path, out_id, params, 0, 0);
    state = rv_irq_save();
    struct codec_stream *left = handoff.parser;
    handoff.parser = 0;
    handoff.path = 0;
    rv_irq_restore(state);
    /* Apple made no stream for it (no slot, or no memory), or made one and
     * dropped it with the parser (fewer than 4 free blocks). */
    uint32_t id = UINT32_MAX;
    if (left) {
        stream_discard(left);
    } else if (result != MediaStreamOpen_Failed) {
        id = *(const uint32_t *)out_id;
        stream_opened(parser, id);
    }
    startup_trace(STARTUP_OPEN_END, id);
    done();
    return result;
}

/* Reuse the open parser's size to avoid reopening each file during
 * synchronous look-ahead. A silent placeholder only needs one block. */
static uint32_t on_count(uint32_t stream, uint32_t out_blocks, const void *hook)
{
    const void *parser = *(const void *const *)(stream + MediaStream_parser);
    uint32_t blocks = stream_reservation(parser);
    if (!blocks)
        return rv_hook_next(hook, stream, out_blocks, 0, 0, 0, 0);
    *(uint32_t *)out_blocks = blocks;
    return 0;
}

/* (loader, start, end): a selected track that fails to start moves on to
 * the next playable track at once, with the event a failed stream start
 * posts. */
static uint32_t on_start(uint32_t loader, uint32_t start, uint32_t end, const void *hook)
{
    startup_trace(STARTUP_STREAM_START, *(const uint32_t *)(loader + TrackLoader_current));
    uint32_t result = rv_hook_next(hook, loader, start, end, 0, 0, 0);
    if (result == TrackLoader_StreamStarted) {
        failed_starts = 0;
    } else if (*(const int32_t *)(loader + TrackLoader_current) == -1 &&
               failed_starts < FAILED_STARTS_MAX) {
        failed_starts++;
        MediaPlayer_PostPlaybackEvent(MediaPlaybackEvent_StreamFailed);
    }
    return result;
}

/* (writer, indent): one entry per named codec, shaped like Apple's WAV
 * entry, before the AudioCodecs dict closes. */
static uint32_t on_codecs(uint32_t writer, uint32_t indent, const void *hook)
{
    void *w = (void *)writer;
    use();
    for (int i = 0; i < CODEC_BOUND_MAX; i++) {
        const struct codec *codec = bound[i];
        if (!codec || !codec->name)
            continue;
        PlistWriter_OpenDict(w, codec->name, CODEC_INDENT);
        PlistWriter_WriteBool(w, "Mono", 1, VALUE_INDENT);
        PlistWriter_WriteBool(w, "Stereo", 1, VALUE_INDENT);
        PlistWriter_WriteBool(w, "Multichannel", 0, VALUE_INDENT);
        PlistWriter_WriteInteger(w, "MaximumSampleRate", (int32_t)codec->rate_max, VALUE_INDENT);
        if (codec->bits_max)
            PlistWriter_WriteInteger(w, "MaximumBitDepth", codec->bits_max, VALUE_INDENT);
        PlistWriter_CloseDict(w, CODEC_INDENT);
    }
    done();
    return rv_hook_next(hook, writer, indent, 0, 0, 0, 0);
}

/* Apple's live parsers call the library's vtable and its decoder sits in
 * Apple's decoder slot, so the library leaves once Apple has let go of
 * both. */
static void unload(void)
{
    stream_release_all();
    decoder_release(0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_MediaStream_Open_CreateParser_call, on_create),
    RV_HOOK_FILTER(RV_SITE_TrackLoader_OpenUpcoming_OpenStream_call, on_upcoming),
    RV_HOOK_FILTER(RV_SITE_MediaStream_ReserveBlocks_CountFileBlocks_call, on_count),
    RV_HOOK_FILTER(RV_SITE_MeCCATrackLoader_StartStream_slot, on_start),
    RV_HOOK_FILTER(RV_SITE_SysInfo_AudioCodecs_CloseDict_call, on_codecs),
    RV_HOOK_FILTER(RV_SITE_IRAM_StreamController_Get_target, decoder_sm1_controller),
    RV_HOOK_FILTER(RV_SITE_MeCCA_LoadInit_ALACImage_call, sm1_init_image),
    RV_HOOK_FILTER(RV_SITE_MeCCA_LoadDecoder_ALACImage_call, sm1_decode_image),
    RV_HOOK_FILTER(RV_SITE_AudioDecoder_SelectForCodec_entry, decoder_on_select),
    RV_HOOK_FILTER_AT(RV_SITE_AudioOutputQueue_Get_call, startup_output, RV_AUDIO_STAGE_DITHER + 1),
};

static const struct codec_service service = {.bind_pcm16 = bind_pcm16};

static const struct rv_descriptor library = {
    .size = sizeof library,
    .service = &service,
    RV_HOOKS(hooks),
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle self)
{
    codec_self = self;
    startup_init();
    return &library;
}
