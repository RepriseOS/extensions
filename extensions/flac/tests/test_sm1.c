/* SPDX-License-Identifier: GPL-3.0-only */

/* Host regression test for FLAC extension registration and session dispatch:
 * - Calls rv_module_entry() from extensions/flac/main.c directly
 * - Exercises codec->framer.open/next/close + codec->decoder.start/reset/stop
 * - Exercises registered sm1->supports + sm1->packet on 16-bit/44.1 kHz FLAC
 *   (regression for unwrapping flac_session->inner instead of passing the
 *   wrapper struct to flac_sm1_packet)
 * - Exercises ARM libffmpegFLAC fallback on 24-bit/96 kHz FLAC. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flac.h"
#include "rv_api.h"

extern const struct rv_descriptor *rv_module_entry(rv_extension_handle handle);

/* Stubs for RVX and codec library imports used by flac/main.c and sm1_packet.c. */
static const struct codec *registered_codec;
static const struct codec_sm1_decoder *registered_sm1;

void *rv_alloc(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    return calloc(1, bytes ? bytes : 1);
}

void rv_free(rv_extension_handle self, void *block)
{
    (void)self;
    free(block);
}

void codec_bind_sm1(const struct codec *codec, const struct codec_sm1_decoder *decoder)
{
    registered_codec = codec;
    registered_sm1 = decoder;
}

void codec_unbind(const struct codec *codec)
{
    assert(codec == registered_codec);
    registered_codec = 0;
    registered_sm1 = 0;
}

struct codec_stream {
    const uint8_t *data;
    uint32_t size;
};

uint32_t codec_read(struct codec_stream *stream, uint64_t offset, void *buffer, uint32_t bytes)
{
    if (offset >= stream->size)
        return 0;
    uint32_t rem = stream->size - (uint32_t)offset;
    uint32_t take = bytes < rem ? bytes : rem;
    memcpy(buffer, stream->data + offset, take);
    return take;
}

uint64_t codec_file_size(struct codec_stream *stream)
{
    return stream->size;
}

static uint8_t *read_all(const char *path, uint32_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    assert(fp);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long len = ftell(fp);
    assert(len > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    uint8_t *buf = calloc((size_t)len + 16u, 1);
    assert(buf);
    assert(fread(buf, 1, (size_t)len, fp) == (size_t)len);
    fclose(fp);
    *out_size = (uint32_t)len;
    return buf;
}

struct frame_slice {
    const uint8_t *data;
    uint32_t bytes;
};

struct feed_ctx {
    const struct frame_slice *frames;
    uint32_t count;
    uint32_t index;
};

static int feed_fetch(void *context, const uint8_t **data, uint32_t *bytes)
{
    struct feed_ctx *c = context;
    if (c->index >= c->count)
        return 0;
    *data = c->frames[c->index].data;
    *bytes = c->frames[c->index].bytes;
    ++c->index;
    return 1;
}

static void feed_release(void *context)
{
    (void)context;
}

static uint32_t frame_file(const struct codec *c, void *framer, uint8_t *data, uint32_t size,
                           struct frame_slice *out, uint32_t cap)
{
    uint32_t pos = 0, count = 0;
    while (pos < size) {
        struct codec_chunk chunk = {0};
        int got = c->framer.next(framer, data + pos, size - pos, pos, &chunk);
        if (got) {
            assert(count < cap);
            out[count++] = (struct frame_slice){data + pos + chunk.start, chunk.bytes};
        }
        if (!chunk.consumed)
            break;
        pos += chunk.consumed;
    }
    return count;
}

static void test_sm1_16bit(const char *flac_path, const char *pkt_path)
{
    uint32_t size = 0;
    uint8_t *data = read_all(flac_path, &size);
    struct codec_stream stream = {data, size};
    struct codec_format format = {0};
    void *framer = 0;
    assert(registered_codec->framer.open(&stream, &format, &framer) == CODEC_OPEN_STARTED);
    assert(format.rate == 44100 && format.bits == 16 && format.channels == 2);
    assert(registered_sm1->supports(&format) == 1);

    struct frame_slice slices[16];
    uint32_t n_slices = frame_file(registered_codec, framer, data, size, slices, 16);
    assert(n_slices == 2);

    void *state = 0;
    assert(registered_codec->decoder.start(&state, &format, framer) == 0);
    assert(state != 0);

    FILE *pkt_fp = fopen(pkt_path, "wb");
    assert(pkt_fp);

    /* Pass 1: registered start -> registered sm1->packet until EOF. */
    struct feed_ctx feed = {slices, n_slices, 0};
    uint64_t target = 0;
    struct codec_packet_source source = {&feed, feed_fetch, feed_release, &target, 4096, 0x12345678};
    uint32_t total_frames = 0;
    for (;;) {
        uint8_t *pkt = 0;
        uint32_t bytes = 0, frames = 0;
        uint64_t first = 0;
        int rc = registered_sm1->packet(state, &source, &pkt, &bytes, &first, &frames);
        assert(rc == 0);
        if (!frames)
            break;
        assert(first == total_frames);
        assert(bytes > 0 && pkt != 0);
        assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
        assert(fwrite(pkt, 1, bytes, pkt_fp) == bytes);
        total_frames += frames;
    }
    assert(total_frames == format.frames);

    /* Pass 2: registered reset -> registered sm1->packet replays cleanly. */
    registered_codec->decoder.reset(state, 0);
    feed.index = 0;
    source.limit = 64;
    uint32_t replay_frames = 0;
    for (;;) {
        uint8_t *pkt = 0;
        uint32_t bytes = 0, frames = 0;
        uint64_t first = 0;
        assert(registered_sm1->packet(state, &source, &pkt, &bytes, &first, &frames) == 0);
        if (!frames)
            break;
        assert(first == replay_frames && frames == 64);
        if (first % 192)
            assert(bytes == 21);
        else
            assert(bytes > 21);
        assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
        assert(fwrite(pkt, 1, bytes, pkt_fp) == bytes);
        replay_frames += frames;
    }
    fclose(pkt_fp);
    assert(replay_frames == format.frames);

    /* A damaged frame emits a silence record, even on a seek into its middle. */
    registered_codec->decoder.reset(state, 0);
    feed.index = 0;
    target = 96;
    size_t frame_offset = (size_t)(slices[0].data - data);
    data[frame_offset + slices[0].bytes - 1] ^= 1;
    uint8_t *pkt = 0;
    uint32_t bytes = 0, frames = 0;
    uint64_t first = 0;
    assert(registered_sm1->packet(state, &source, &pkt, &bytes, &first, &frames) == 0);
    assert(first == target && frames == 64 && bytes == 21);
    assert(!pkt[18] && !pkt[19] && !pkt[20]);

    registered_codec->decoder.stop(state);
    registered_codec->framer.close(framer);
    free(data);
}

static void test_crc(void)
{
    uint8_t input[1032];
    for (unsigned i = 0; i < sizeof input; ++i)
        input[i] = (uint8_t)(i * 71 + (i >> 3));
    for (unsigned start = 0; start < 8; ++start) {
        uint16_t crc = 0;
        for (unsigned i = 0; i <= 1024; ++i) {
            assert(flac_crc16(input + start, i) == crc);
            crc ^= (uint16_t)input[start + i] << 8;
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc << 1) ^ ((crc & 0x8000) ? 0x8005 : 0);
        }
    }
}

static void test_arm_24bit(const char *flac_path, uint32_t rate, uint8_t depth)
{
    uint32_t size = 0;
    uint8_t *data = read_all(flac_path, &size);
    struct codec_stream stream = {data, size};
    struct codec_format format = {0};
    void *framer = 0;
    assert(registered_codec->framer.open(&stream, &format, &framer) ==
           CODEC_OPEN_STARTED);
    assert(format.rate == rate && format.depth == depth && format.bits == 24 &&
           format.channels == 2);
    assert(registered_sm1->supports(&format) == 0);

    struct frame_slice slices[8];
    uint32_t n_slices = frame_file(registered_codec, framer, data, size, slices, 8);
    assert(n_slices == 1);

    void *state = 0;
    assert(registered_codec->decoder.start(&state, &format, framer) == 0);
    int32_t *planes[2] = {0, 0};
    int more = 0;
    int got = registered_codec->decoder.decode(state, slices[0].data, slices[0].bytes, planes,
                                               &more);
    assert(got == 192);
    int scale = 1 << (depth - 24);
    for (int i = 0; i < 192; ++i) {
        int32_t exp_l = (i * 1024 - 90000) * scale;
        int32_t exp_r = (-i * 768 + 70000) * scale;
        assert(planes[0][i] == exp_l);
        assert(planes[1][i] == exp_r);
    }

    registered_codec->decoder.stop(state);
    registered_codec->framer.close(framer);
    free(data);
}

int main(int argc, char **argv)
{
    assert(argc == 5);
    test_crc();
    const struct rv_descriptor *desc = rv_module_entry((rv_extension_handle)1);
    assert(desc && desc->unload);
    assert(registered_codec && registered_sm1);
    assert(registered_sm1->image && registered_sm1->packet && registered_sm1->supports);

    test_sm1_16bit(argv[1], argv[2]);
    test_arm_24bit(argv[3], 96000, 24);
    test_arm_24bit(argv[4], 44100, 29);

    desc->unload();
    assert(!registered_codec && !registered_sm1);
    return 0;
}
