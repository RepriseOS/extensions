/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "oggopus.h"
#include "opus.h"

void *_ogg_malloc(size_t bytes) { return malloc(bytes); }
void _ogg_free(void *block) { free(block); }

int main(void)
{
    struct oggopus opus = {.channels = 2, .preskip = 312};
    struct oggopus_decoder a = {.packed = 1}, b = {.q12 = 1};
    a.decoder = malloc(opus_decoder_get_size(2));
    b.decoder = malloc(opus_decoder_get_size(2));
    assert(!oggopus_decoder_init(&a, &opus) && !oggopus_decoder_init(&b, &opus));
    uint32_t seed = 7;
    const uint8_t toc[] = {0xfc, 0xf8, 0xe4, 0xec, 0xf4, 0xed, 0xfc, 0x78, 0xfc, 0xfc};
    for (int pass = 0; pass < 2; pass++) {
        oggopus_reset(&a, pass);
        oggopus_reset(&b, pass);
        for (size_t t = 0; t < sizeof toc; t++) {
            uint8_t packet[241] = {toc[t]};
            for (size_t i = 1; i < sizeof packet; i++) {
                seed = seed * 1664525u + 1013904223u;
                packet[i] = seed >> 24;
            }
            const int16_t *ref, *pcm;
            int more = 0;
            int n = oggopus_decode(&a, packet, sizeof packet, &ref, &more);
            assert(n > 0 && !more);
            assert(oggopus_decode(&b, packet, sizeof packet, &pcm, &more) == n && !more);
            assert(!!b.wide_output == (t != 5 && t != 7 && t != 8));
            for (int i = 0; i < 2 * n; i++) {
                int32_t value = b.wide_output ?
                    b.wide_output[(i & 1) * b.pcm_frames + i / 2] : pcm[i] * 4096;
                int sample = (value + 2048) >> 12;
                if (sample < -32768) sample = -32768;
                if (sample > 32767) sample = 32767;
                assert(sample == ref[i]);
                fwrite(&value, sizeof value, 1, stdout);
            }
        }
    }
    oggopus_decoder_clear(&a);
    oggopus_decoder_clear(&b);
    free(a.decoder);
    free(b.decoder);
}
