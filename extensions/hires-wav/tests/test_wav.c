/* SPDX-License-Identifier: GPL-3.0-only */
#include "wav.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int32_t reference(uint64_t bits, int width, int format)
{
    if (format == WAV_INTEGER)
        return width == 2 ? (int16_t)bits : (int32_t)bits >> 2;
    double x;
    if (width == 4) {
        float f;
        uint32_t word = (uint32_t)bits;
        memcpy(&f, &word, sizeof f);
        x = f;
    } else {
        memcpy(&x, &bits, sizeof x);
    }
    const int scale = 1 << 29;
    if (isnan(x) || fabs(x) >= 1)
        return signbit(x) ? -scale : scale;
    return (int32_t)(x * scale);
}

static void check_layout(int format, int width, int big, int channels, int offset)
{
    enum { frames = WAV_CHUNK_FRAMES - 1 };
    _Alignas(4) static uint8_t input[frames * 16 + 4];
    static int32_t expected[frames * 2], left[WAV_CHUNK_FRAMES], right[WAV_CHUNK_FRAMES];
    struct wav_decoder d = {
        .wav = {.format = format, .width = width, .big_endian = big, .channels = channels},
        .planes = {left, right},
    };
    uint8_t *at = input + offset;
    uint64_t bits = 1;
    for (int i = 0; i < frames * channels; ++i) {
        bits = bits * UINT64_C(6364136223846793005) + 1;
        uint64_t value = bits;
        if (format == WAV_FLOAT) {
            /* Sweep every exponent, including subnormals, infinities and NaNs. */
            unsigned shift = width == 4 ? 23 : 52;
            uint64_t exponent = (unsigned)i % (width == 4 ? 256 : 2048);
            uint64_t fraction = i < 2048 ? 0 : bits & ((UINT64_C(1) << shift) - 1);
            value = (bits >> 63) << (width * 8 - 1) | exponent << shift | fraction;
        }
        expected[i] = reference(value, width, format);
        for (int j = 0; j < width; ++j)
            at[i * width + (big ? width - 1 - j : j)] = (uint8_t)(value >> (8 * j));
    }
    int32_t *planes[2];
    d.convert = wav_converter_for(&d.wav);
    unsigned bytes = frames * width * channels;
    assert(wav_decode(&d, at, bytes, planes) == frames);
    for (int i = 0; i < frames * channels; ++i)
        assert(planes[i % channels][i / channels] == expected[i]);
    if (width == 2) {
        const int16_t *pcm;
        assert(wav_decode_pcm16(&d, at, bytes, &pcm) == frames);
        for (int i = 0; i < frames * channels; ++i)
            assert(pcm[i] == expected[i]);
    }
}

static void check_seek(unsigned decoded_block)
{
    unsigned block = decoded_block ? decoded_block : WAV_CHUNK_FRAMES;
    struct wav wav = {.data = 54, .width = 3, .channels = 2,
                      .frames = 2 * block + 7, .decoded_block = decoded_block};
    uint64_t offset, start;
    struct codec_chunk chunk;
    assert(!wav_seek(&wav, wav.frames, &offset, &start));
    assert(start == 2 * block && offset == 54 + start * 6);
    assert(!wav_next(&wav, NULL, 41, offset, &chunk) && !chunk.consumed);
    assert(wav_next(&wav, NULL, 42, offset, &chunk) == 1);
    assert(chunk.frame == start && chunk.frames == 7 && chunk.bytes == 42);
}

int main(void)
{
    struct wav stock = {.riff = 1, .format = WAV_INTEGER, .channels = 2, .width = 2, .rate = 48000};
    assert(wav_stock(&stock));
    stock.extensible = 1;
    assert(!wav_stock(&stock));
    stock.extensible = 0;
    stock.rate = 96000;
    assert(!wav_stock(&stock));

    for (int big = 0; big < 2; ++big)
        for (int ch = 1; ch <= 2; ++ch)
            for (int off = 0; off < 4; ++off) {
                check_layout(WAV_INTEGER, 2, big, ch, off);
                check_layout(WAV_INTEGER, 4, big, ch, off);
                check_layout(WAV_FLOAT, 4, big, ch, off);
                check_layout(WAV_FLOAT, 8, big, ch, off);
            }
    check_seek(0);
    check_seek(CODEC_SM1_PCM_FRAMES);
    puts("WAV/AIFF conversion and seek tests passed");
}
