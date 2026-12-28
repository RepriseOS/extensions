/* SPDX-License-Identifier: GPL-3.0-only */

/* Host regression test for the FLAC decoder module and its session dispatch:
 * - Calls rv_module_entry() from extensions/flac/decoder.c directly
 * - Exercises codec->framer.open/next/close + codec->decoder.start/reset/stop
 * - Exercises the service's sm1->supports + sm1->packet on 16-bit/44.1 kHz FLAC
 *   (regression for unwrapping flac_session->inner instead of passing the
 *   wrapper struct to flac_sm1_packet)
 * - Exercises ARM libffmpegFLAC fallback on 24-bit/96 kHz FLAC. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec_module.h"
#include "flac.h"
#include "flac_dma.h"
#include "rv_api.h"

extern const struct rv_descriptor *rv_module_entry(rv_extension_handle handle);

/* Stubs for RVX and codec library imports used by flac/decoder.c and sm1_packet.c. */
static const struct codec_module *module;
static const struct codec_sm1_decoder *sm1;

void *rv_alloc(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    return calloc(1, bytes ? bytes : 1);
}

static struct flac_dma dma;

const void *rv_module_service(rv_extension_handle self, uint32_t index)
{
    (void)self;
    assert(!index);
    return &dma;
}

void rv_free(rv_extension_handle self, void *block)
{
    (void)self;
    free(block);
}

struct codec_stream {
    const uint8_t *data;
    uint32_t size;
};

uint32_t codec_read(struct codec_stream *stream, uint64_t offset, void *buffer,
                    uint32_t bytes)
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

static uint32_t frame_file(const struct codec_module *c, void *framer, uint8_t *data,
                           uint32_t size, struct frame_slice *out, uint32_t cap)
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

static void advance_seed(struct codec_packet_source *source, uint32_t frames)
{
    for (unsigned i = 0; i < frames * 4; i++)
        source->seed = 1664525u * source->seed + 1013904223u;
}

static void test_sm1(const char *flac_path, const char *pkt_path, int mono)
{
    uint32_t size = 0;
    uint8_t *data = read_all(flac_path, &size);
    struct codec_stream stream = {data, size};
    struct codec_format format = {0};
    void *framer = 0;
    assert(module->framer.open(&stream, &format, &framer) == CODEC_OPEN_STARTED);
    assert(format.rate == 44100 && format.bits == (mono ? 24 : 16) &&
           format.channels == (mono ? 1 : 2));
#ifndef FLAC_SM1_MONO24
    if (mono) {
        assert(!sm1->supports(&format));
        module->framer.close(framer);
        free(data);
        return;
    }
#endif
    assert(sm1->supports(&format) == 1);

    struct frame_slice slices[16];
    uint32_t n_slices = frame_file(module, framer, data, size, slices, 16);
    assert(n_slices == 2);

    void *state = 0;
    assert(module->decoder.start(&state, &format, framer) == 0);
    assert(state != 0);

    FILE *pkt_fp = fopen(pkt_path, "wb");
    assert(pkt_fp);

    /* Pass 1: registered start -> registered sm1->packet until EOF. */
    struct feed_ctx feed = {slices, n_slices, 0};
    uint64_t target = 0;
    struct codec_packet_source source = {&feed,   feed_fetch, feed_release,
                                         &target, 4096,       0x12345678};
    uint32_t total_frames = 0;
    for (;;) {
        uint8_t *pkt = 0;
        uint32_t bytes = 0, frames = 0;
        uint64_t first = 0;
        int rc = sm1->packet(state, &source, &pkt, &bytes, &first, &frames);
        assert(rc == 0);
        if (!frames)
            break;
        assert(first == total_frames);
        assert(bytes > 0 && pkt != 0);
        assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
        assert(fwrite(pkt, 1, bytes, pkt_fp) == bytes);
        if (format.bits > 16)
            advance_seed(&source, frames);
        total_frames += frames;
    }
    assert(total_frames == format.frames);

    /* Pass 2: registered reset -> registered sm1->packet replays cleanly. */
    module->decoder.reset(state, 0);
    feed.index = 0;
    source.limit = 64;
    source.seed = 0x12345678;
    uint32_t replay_frames = 0;
    for (;;) {
        uint8_t *pkt = 0;
        uint32_t bytes = 0, frames = 0;
        uint64_t first = 0;
        assert(sm1->packet(state, &source, &pkt, &bytes, &first, &frames) == 0);
        if (!frames)
            break;
        assert(first == replay_frames && frames == 64);
        if (first % 192)
            assert(bytes == 21);
        else
            assert(bytes > 21);
        assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
        assert(fwrite(pkt, 1, bytes, pkt_fp) == bytes);
        if (format.bits > 16)
            advance_seed(&source, frames);
        replay_frames += frames;
    }
    assert(replay_frames == format.frames);
    if (!mono) {
        /* Seek into an output slot and within 18 frames of the next header. */
        for (unsigned seek = 37; seek <= 174; seek += 137) {
            module->decoder.reset(state, 0);
            feed.index = 0;
            target = seek;
            uint32_t pos = seek;
            while (pos < format.frames) {
                uint8_t *packet = NULL;
                uint32_t bytes = 0, frames = 0;
                uint64_t first = 0;
                assert(!sm1->packet(state, &source, &packet, &bytes, &first, &frames));
                assert(first == pos && frames && frames <= source.limit);
                if (pos == seek) {
                    /* A nonzero START forces the slow decoder on the iPod. */
                    assert(bytes > 21 && packet[4] == 1);
                    assert(!packet[9] && !packet[10]);
                    assert(!packet[11] && packet[12] == 192);
                    assert(!packet[13] && packet[14] == seek);
                }
                assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
                assert(fwrite(packet, 1, bytes, pkt_fp) == bytes);
                pos += frames;
            }
            assert(pos == format.frames);
        }
    }
    fclose(pkt_fp);

    /* A damaged frame emits a silence record, even on a seek into its middle. */
    module->decoder.reset(state, 0);
    feed.index = 0;
    target = 96;
    size_t frame_offset = (size_t)(slices[0].data - data);
    data[frame_offset + slices[0].bytes - 1] ^= 1;
    uint8_t *pkt = 0;
    uint32_t bytes = 0, frames = 0;
    uint64_t first = 0;
    assert(sm1->packet(state, &source, &pkt, &bytes, &first, &frames) == 0);
    assert(first == target && frames == 64 && bytes == 21);
    assert(!pkt[18] && !pkt[19] && !pkt[20]);

    module->decoder.stop(state);
    module->framer.close(framer);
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

static void test_arm(const char *flac_path, uint32_t rate, uint8_t bits, uint8_t depth)
{
    uint32_t size = 0;
    uint8_t *data = read_all(flac_path, &size);
    struct codec_stream stream = {data, size};
    struct codec_format format = {0};
    void *framer = 0;
    assert(module->framer.open(&stream, &format, &framer) == CODEC_OPEN_STARTED);
    assert(format.rate == rate && format.depth == depth && format.bits == bits &&
           format.channels == 2);
    assert(sm1->supports(&format) == 0);

    struct frame_slice slices[8];
    uint32_t n_slices = frame_file(module, framer, data, size, slices, 8);
    assert(n_slices == 1);

    void *state = 0;
    assert(module->decoder.start(&state, &format, framer) == 0);
    int32_t *planes[2] = {0, 0};
    int more = 0;
    int got =
        module->decoder.decode(state, slices[0].data, slices[0].bytes, planes, &more);
    assert(got == (bits == 16 ? 4096 : 192));
    int scale = 1 << (depth - bits);
    for (int i = 0; i < got; ++i) {
        int32_t exp_l = (bits == 16 ? i - 2048 : i * 1024 - 90000) * scale;
        int32_t exp_r = (bits == 16 ? 2048 - i : -i * 768 + 70000) * scale;
        assert(planes[0][i] == exp_l);
        assert(planes[1][i] == exp_r);
    }

    module->decoder.stop(state);
    module->framer.close(framer);
    free(data);
}

int main(int argc, char **argv)
{
    assert(argc == 9);
    test_crc();
    const struct rv_descriptor *desc = rv_module_entry((rv_extension_handle)1);
    assert(desc && desc->service);
    module = desc->service;
    sm1 = module->sm1;
    assert(sm1);
    assert(sm1->image && sm1->packet && sm1->supports);

    test_sm1(argv[1], argv[2], 0);
    test_sm1(argv[7], argv[8], 1);
    test_arm(argv[3], 96000, 24, 24);
    test_arm(argv[4], 44100, 24, 29);
    test_arm(argv[5], 44100, 16, 29);
    test_arm(argv[6], 48000, 16, 29);

    rv_free(0, dma.allocation);
    return 0;
}
