/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wav.h"
#include "wv.h"

void wv_split_stereo(int32_t *p, int32_t *right, uint32_t frames)
{
    for (uint32_t i = 0; i < frames; ++i) {
        p[i] = p[2 * i];
        right[i] = p[2 * i + 1];
    }
}

static void *allocate(void *ctx, uint32_t n)
{
    (void)ctx;
    return malloc(n);
}

static void release(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

static void check_wav(int channels, int width, int big, int bias)
{
    struct wav_decoder d = {.wav = {.width = width, .channels = channels,
                                     .big_endian = big, .unsigned8 = bias}};
    d.convert = wav_converter_for(&d.wav);
    uint8_t input[1024];
    for (int i = 0; i < 1024; ++i)
        input[i] = (uint8_t)(i * 11 + i / 256);
    int32_t left[1024], right[1024];
    d.planes[0] = malloc(2048);
    const int16_t *pcm;
    int n = wav_decode_pcm16(&d, input, sizeof input, &pcm);
    assert(n == 1024 / (width * channels));
    d.convert(input, left, channels == 1 ? NULL : right, n);
    for (int i = 0; i < n; ++i) {
        assert(left[i] == pcm[i * channels]);
        if (channels == 2)
            assert(right[i] == pcm[i * channels + 1]);
    }
    free(d.planes[0]);
}

static void check_wv_code(unsigned range, unsigned raw, unsigned bits, int expected)
{
    for (unsigned sign = 0; sign < 2; ++sign) {
        for (int bytes = 1; bytes <= 3; bytes += 2) {
            /* A one after the sign must survive both the tail and the wide refill. */
            uint8_t input[3] = {raw | (sign << bits) | (2u << bits)};
            Bitstream stream;
            bs_open_read(&stream, input, input + bytes, NULL, 0);
            struct words_data w = {.holding_zero = 1};
            w.c[0].median[0] = range << 4;
            int32_t value;
            assert(get_words(&value, 1, MONO_FLAG, &w, &stream) == 1);
            assert(value == (sign ? ~expected : expected));
            assert(getbit(&stream) && !stream.error);
        }
    }
}

static void check_wv(const char *file, int channels)
{
    FILE *f = fopen(file, "rb");
    uint8_t input[65536];
    assert(f);
    size_t bytes = fread(input, 1, sizeof input, f);
    fclose(f);
    struct wv wv = {.channels = channels, .first_bytes = bytes};
    struct wv_decoder a, b, wide;
    assert(!wv_decoder_init(&a, &wv, allocate, release, NULL));
    assert(!wv_decoder_init(&b, &wv, allocate, release, NULL));
    assert(!wv_decoder_init(&wide, &wv, allocate, release, NULL));
    const uint8_t *chunk = input;
    int more = 0, packed_more = 0, wide_more = 0, count = 0;
    const int32_t *interleaved;
    assert(wv_decode_interleaved(&wide, chunk, bytes, &interleaved, &wide_more) == WV_SLICE);
    assert(wide_more);
    wv_reset(&wide);
    assert(wv_decode_interleaved(&wide, NULL, 0, &interleaved, &wide_more) < 0);
    do {
        int32_t *planes[2];
        const int16_t *pcm;
        int n = wv_decode(&a, chunk, bytes, planes, &more);
        assert(n > 0 && wv_decode_pcm16(&b, chunk, bytes, &pcm, &packed_more) == n);
        assert(wv_decode_interleaved(&wide, chunk, bytes, &interleaved, &wide_more) == n);
        assert(more == packed_more && more == wide_more);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < channels; ++c) {
                assert(pcm[i * channels + c] == ((planes[c][i] + 4096) >> 13));
                assert(interleaved[i * channels + c] == planes[c][i]);
            }
        count += n;
        chunk = NULL;
    } while (more);
    assert(count > WV_SLICE && !a.context.stream.mute_error);
    wv_reset(&b);
    assert(wv_decode_pcm16(&b, NULL, 0, NULL, &more) < 0);
    wv_decoder_free(&a);
    wv_decoder_free(&b);
    wv_decoder_free(&wide);
}

int main(int argc, char **argv)
{
    check_wv_code(0, 0, 0, 0);
    check_wv_code(7, 5, 3, 3);
    check_wv_code(10, 4, 3, 4);
    check_wv_code(10, 5, 4, 5);
    check_wv_code(10, 13, 4, 6);
    check_wv_code(10, 15, 4, 10);
    for (int ch = 1; ch <= 2; ++ch) {
        for (int i = 0; i <= 1; ++i) {
            check_wav(ch, 1, 0, i);
            check_wav(ch, 2, i, 0);
        }
        if (argc == 3)
            check_wv(argv[ch], ch);
    }
}
