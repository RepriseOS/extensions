/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "oggopus.h"
#include "opus.h"

void *_ogg_malloc(size_t bytes)
{
    return malloc(bytes);
}

void _ogg_free(void *block)
{
    free(block);
}

static const uint8_t toc[] = {0xfc, 0xf8, 0xe4, 0xec, 0xf4,
                              0xed, 0xfc, 0x78, 0xfc, 0xfc};
static uint8_t payload[sizeof toc][241];
static unsigned index_in;
static int borrowed;

static int fetch(void *ctx, const uint8_t **data, uint32_t *size)
{
    (void)ctx;
    assert(!borrowed);
    if (index_in == sizeof toc)
        return 0;
    *data = payload[index_in++];
    *size = sizeof payload[0];
    borrowed = 1;
    return 1;
}

static void release(void *ctx)
{
    (void)ctx;
    assert(borrowed);
    borrowed = 0;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    FILE *pkt = fopen(argv[1], "wb"), *pcm = fopen(argv[2], "wb");
    assert(pkt && pcm);
    uint32_t seed = 7;
    for (unsigned i = 0; i < sizeof toc; ++i) {
        payload[i][0] = toc[i];
        for (unsigned j = 1; j < sizeof payload[i]; ++j) {
            seed = seed * 1664525u + 1013904223u;
            payload[i][j] = seed >> 24;
        }
    }
    const int16_t gains[] = {0, 0, 257, 0, 257, -456, -32768, 9216, 32767};
    for (unsigned pass = 0; pass < sizeof gains / sizeof gains[0]; ++pass) {
        int ch = pass == 3 || pass == 4 ? 1 : 2;
        struct oggopus opus = {
            .channels = ch, .preskip = 312, .samples = 6503, .gain = gains[pass]};
        struct oggopus_decoder a = {.packed = 1}, b = {.packed = 1, .q12 = 1};
        a.decoder = malloc(opus_decoder_get_size(ch));
        b.decoder = malloc(opus_decoder_get_size(ch));
        assert(!oggopus_decoder_init(&a, &opus) && !oggopus_decoder_init(&b, &opus));
        uint64_t start = pass == 1 ? 80 : 0, target = start ? 1311 : 0;
        struct codec_packet_source src = {
            0, fetch, release, &target, pass == 1 ? 137 : 960, 0};
        oggopus_reset(&a, start);
        oggopus_reset(&b, start);
        uint64_t at = start;
        for (unsigned i = 0; i < sizeof toc; ++i) {
            const int16_t *ref;
            int more = 0;
            int n = oggopus_decode(&a, payload[i], sizeof payload[i], &ref, &more);
            assert(n > 0 && !more);
            for (int j = 0; j < n; ++j, ++at)
                if (at >= target && at < opus.samples) {
                    fwrite(ref + ch * j, 2, 1, pcm);
                    fwrite(ref + ch * j + ch - 1, 2, 1, pcm);
                }
        }
        assert(at >= opus.samples);
        uint8_t *data;
        uint32_t bytes, frames;
        uint64_t first;
        at = target;
        index_in = 0;
        int filtered = 0;
        while (!opus_sm1.packet(&b, &src, &data, &bytes, &first, &frames)) {
            assert(!borrowed && first == at && frames && frames <= src.limit);
            assert(data[2] >= 32 && data[2] <= 37);
            assert(data[3] == (data[2] >= 34 && opus.gain));
            if (data[2] >= 34) {
                assert((data[2] >= 36) == (ch == 1));
                assert(bytes == 4 + 4 * ch * (1 + frames) + 4 * data[3]);
                ++filtered;
            }
            fwrite(&bytes, 4, 1, pkt);
            fwrite(data, 1, bytes, pkt);
            at += frames;
        }
        assert(at == opus.samples && !borrowed);
        if (pass != 1)
            assert(filtered == (opus.gain == 32767 ? 0 : 9));
        oggopus_decoder_clear(&a);
        oggopus_decoder_clear(&b);
        free(a.decoder);
        free(b.decoder);
    }
    fclose(pkt);
    fclose(pcm);
}
