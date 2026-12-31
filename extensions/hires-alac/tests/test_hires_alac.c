/* SPDX-License-Identifier: GPL-3.0-only */

/* Host test of Hi-Res ALAC through the codec interface it binds:
 *   claims                  which paths it claims
 *   apple FILE              the file stays with Apple's player
 *   play FILE PCM RATE CHANNELS BITS BLOCK
 *                           the file plays: the format, every packet framed
 *                           from blocks of BLOCK bytes, the decoded samples
 *                           against PCM (int32 at 29 bits, interleaved), and
 *                           seeks across the file
 *   prefixes FILE           every prefix of the file opens or stays with Apple
 *                           without reading past its end */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec.h"
#include "rv_api.h"

/* The extension's include/string.h, which stands in for the freestanding
 * build's, shadows the host's here. */
int strcmp(const char *a, const char *b);

extern const struct rv_descriptor *rv_module_entry(rv_extension_handle handle);

static const struct codec *bound;
static long live_blocks;

void *rv_alloc(rv_extension_handle self, uint32_t bytes)
{
    (void)self;
    void *block = calloc(1, bytes ? bytes : 1);
    assert(block);
    live_blocks++;
    return block;
}

void rv_free(rv_extension_handle self, void *block)
{
    (void)self;
    if (block)
        live_blocks--;
    free(block);
}

void codec_bind(const struct codec *codec)
{
    bound = codec;
}

void codec_unbind(const struct codec *codec)
{
    assert(codec == bound);
    bound = 0;
}

struct codec_stream {
    const uint8_t *data;
    uint32_t size;
};

uint32_t codec_read(struct codec_stream *stream, uint64_t offset, void *buffer, uint32_t bytes)
{
    if (offset >= stream->size)
        return 0;
    uint32_t left = stream->size - (uint32_t)offset;
    uint32_t take = bytes < left ? bytes : left;
    memcpy(buffer, stream->data + offset, take);
    return take;
}

uint64_t codec_file_size(struct codec_stream *stream)
{
    return stream->size;
}

static uint8_t *read_all(const char *path, uint32_t *size)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    assert(fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    assert(length >= 0);
    assert(fseek(file, 0, SEEK_SET) == 0);
    /* An exact allocation, so that a read past the end shows. */
    uint8_t *data = malloc(length ? (size_t)length : 1);
    assert(data);
    assert(fread(data, 1, (size_t)length, file) == (size_t)length);
    fclose(file);
    *size = (uint32_t)length;
    return data;
}

static void test_claims(void)
{
    static const char *const yes[] = {"/iPod_Control/Music/F00/ABCD.m4a", "x.M4A", ".m4a"};
    static const char *const no[] = {"x.m4b", "x.mp4", "x.m4p", "x.mp3", "m4a", "x.m4a.wav", ""};
    for (unsigned i = 0; i < sizeof yes / sizeof *yes; i++)
        assert(bound->claims(yes[i]));
    for (unsigned i = 0; i < sizeof no / sizeof *no; i++)
        assert(!bound->claims(no[i]));
}

static void test_apple(const char *path)
{
    uint32_t size;
    uint8_t *data = read_all(path, &size);
    struct codec_stream stream = {data, size};
    struct codec_format format;
    void *framer = 0;
    long before = live_blocks;
    assert(bound->framer.open(&stream, &format, &framer) == CODEC_OPEN_APPLE);
    assert(live_blocks == before);
    free(data);
}

static void test_prefixes(const char *path)
{
    uint32_t size;
    uint8_t *data = read_all(path, &size);
    for (uint32_t length = 0; length <= size; length += length < 512 ? 1 : 61) {
        uint8_t *prefix = malloc(length ? length : 1);
        assert(prefix);
        memcpy(prefix, data, length);
        struct codec_stream stream = {prefix, length};
        struct codec_format format;
        void *framer = 0;
        long before = live_blocks;
        enum codec_open_result result = bound->framer.open(&stream, &format, &framer);
        if (result == CODEC_OPEN_STARTED)
            bound->framer.close(framer);
        else
            assert(result == CODEC_OPEN_APPLE);
        assert(live_blocks == before);
        free(prefix);
    }
    free(data);
}

struct packet {
    uint64_t offset, frame;
    uint32_t bytes, frames;
};

/* Frames the file from `from` on, as the library reads it: blocks of
 * `block` bytes, and a packet that runs past a block starts the next one.
 * Stops after `capacity` packets. */
static uint32_t frame_file(void *framer, const uint8_t *data, uint32_t size, uint64_t from,
                           uint32_t block, struct packet *out, uint32_t capacity)
{
    uint32_t count = 0;
    uint64_t at = from, block_start = from;
    while (at < size && count < capacity) {
        uint64_t block_end = block_start + block < size ? block_start + block : size;
        struct codec_chunk chunk;
        memset(&chunk, 0xcc, sizeof chunk);
        uint32_t bytes = (uint32_t)(block_end - at);
        int got = bound->framer.next(framer, (uint8_t *)data + at, bytes, at, &chunk);
        assert(got == 0 || got == 1);
        if (got) {
            assert(chunk.start == 0 && chunk.bytes && chunk.bytes == chunk.consumed);
            assert(chunk.bytes <= bytes);
            out[count++] = (struct packet){at, chunk.frame, chunk.bytes, chunk.frames};
        }
        assert(chunk.consumed <= bytes);
        if (!chunk.consumed) {
            /* A whole packet needs more: the library starts a block here. */
            assert(block_start != at || block_end == size);
            if (block_end == size)
                break;
            block_start = at;
            continue;
        }
        at += chunk.consumed;
        if (at >= block_end)
            block_start = at;
    }
    return count;
}

static void check_samples(int32_t **planes, uint32_t frames, uint32_t channels,
                          const int32_t *expected, uint64_t first, uint64_t total)
{
    assert(first + frames <= total);
    for (uint32_t i = 0; i < frames; i++)
        for (uint32_t c = 0; c < channels; c++)
            if (planes[c][i] != expected[(first + i) * channels + c]) {
                fprintf(stderr, "frame %llu channel %u: %d, want %d\n",
                        (unsigned long long)(first + i), c, planes[c][i],
                        expected[(first + i) * channels + c]);
                abort();
            }
}

static void test_play(const char *path, const char *pcm_path, uint32_t rate, uint32_t channels,
                      uint32_t bits, uint32_t block)
{
    uint32_t size, pcm_size;
    uint8_t *data = read_all(path, &size);
    int32_t *expected = (int32_t *)read_all(pcm_path, &pcm_size);
    uint64_t total = pcm_size / 4 / channels;
    struct codec_stream stream = {data, size};
    struct codec_format format;
    void *framer = 0;
    long before = live_blocks;
    assert(bound->framer.open(&stream, &format, &framer) == CODEC_OPEN_STARTED);
    assert(format.rate == rate && format.channels == channels && format.bits == bits);
    assert(format.depth == 29 && format.frames == total && format.preroll == 0);
    assert(format.chunk_frames_max >= 1 && format.chunk_frames_max <= 4096);

    uint32_t capacity = (uint32_t)(total / 1 + 1);
    struct packet *packets = calloc(capacity, sizeof *packets);
    assert(packets);
    uint32_t count = frame_file(framer, data, size, 0, block, packets, capacity);
    assert(count > 0);
    uint64_t frame = 0;
    for (uint32_t i = 0; i < count; i++) {
        assert(packets[i].frame == frame);
        assert(packets[i].frames >= 1 && packets[i].frames <= format.chunk_frames_max);
        frame += packets[i].frames;
    }
    assert(frame == total);

    void *decoder = 0;
    assert(bound->decoder.start(&decoder, &format, framer) == 0);
    bound->decoder.reset(decoder, 0);
    for (uint32_t i = 0; i < count; i++) {
        int32_t *planes[CODEC_PLANES] = {0};
        int more = 0;
        int frames = bound->decoder.decode(decoder, data + packets[i].offset, packets[i].bytes,
                                           planes, &more);
        assert(!more);
        assert(frames == (int)packets[i].frames);
        check_samples(planes, (uint32_t)frames, channels, expected, packets[i].frame, total);
    }

    /* A packet cut short decodes to an error or to wrong samples, without
     * reading past its buffer, and the next packet still decodes. */
    if (count > 1 && packets[0].bytes > 8) {
        int32_t *planes[CODEC_PLANES] = {0};
        int more = 0;
        bound->decoder.decode(decoder, data + packets[0].offset, packets[0].bytes / 2, planes,
                              &more);
        int frames = bound->decoder.decode(decoder, data + packets[1].offset, packets[1].bytes,
                                           planes, &more);
        assert(frames == (int)packets[1].frames);
        check_samples(planes, (uint32_t)frames, channels, expected, packets[1].frame, total);
    }

    /* Seeks land on the packet that holds the target, and framing from the
     * offset they give continues from there. */
    uint64_t targets[] = {0, 1, total / 3, total / 2 + 7, total - 1, total, total + 4096};
    for (unsigned t = 0; t < sizeof targets / sizeof *targets; t++) {
        uint64_t offset = 0, start = 0;
        assert(bound->framer.seek(framer, targets[t], &offset, &start) == 0);
        uint64_t target = targets[t] < total ? targets[t] : total - 1;
        uint32_t i = 0;
        while (i < count && packets[i].offset != offset)
            i++;
        assert(i < count);
        assert(packets[i].frame == start);
        assert(start <= target && target < start + packets[i].frames);
        bound->decoder.reset(decoder, start);
        struct packet after[2];
        uint32_t n = frame_file(framer, data, size, offset, block, after, 2);
        assert(n >= 1 && after[0].offset == offset && after[0].frame == start);
        int32_t *planes[CODEC_PLANES] = {0};
        int more = 0;
        int frames = bound->decoder.decode(decoder, data + after[0].offset, after[0].bytes,
                                           planes, &more);
        assert(frames == (int)after[0].frames);
        check_samples(planes, (uint32_t)frames, channels, expected, start, total);
    }

    /* Bytes in the middle of a packet: the framer moves on to the next one. */
    if (count > 2) {
        uint64_t offset = 0, start = 0;
        assert(bound->framer.seek(framer, 0, &offset, &start) == 0);
        uint64_t middle = packets[1].offset + packets[1].bytes / 2;
        struct packet after[1];
        assert(frame_file(framer, data, size, middle, block, after, 1) == 1);
        assert(after[0].offset == packets[2].offset && after[0].frame == packets[2].frame);
    }

    bound->decoder.stop(decoder);
    bound->framer.close(framer);
    assert(live_blocks == before);
    free(packets);
    free(expected);
    free(data);
}

int main(int argc, char **argv)
{
    static const int handle;
    const struct rv_descriptor *descriptor = rv_module_entry((rv_extension_handle)&handle);
    assert(descriptor && bound);
    assert(argc >= 2);
    if (!strcmp(argv[1], "claims"))
        test_claims();
    else if (!strcmp(argv[1], "apple") && argc == 3)
        test_apple(argv[2]);
    else if (!strcmp(argv[1], "prefixes") && argc == 3)
        test_prefixes(argv[2]);
    else if (!strcmp(argv[1], "play") && argc == 8)
        test_play(argv[2], argv[3], (uint32_t)atoi(argv[4]), (uint32_t)atoi(argv[5]),
                  (uint32_t)atoi(argv[6]), (uint32_t)atoi(argv[7]));
    else
        return 2;
    descriptor->unload();
    assert(!bound);
    return 0;
}
