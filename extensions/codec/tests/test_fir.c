/* SPDX-License-Identifier: GPL-3.0-only */

/* Host regression tests for codec SM1 2x half-band FIR packetization:
 * - render_fir truncated input must stop after draining the filter tail
 * - raw_packet_fir must drain remaining filter output when EOF hits after
 *   lookahead consumption (e.g. 514 stereo frames @ 96 kHz -> 257 out frames)
 * - Optional packet dump for x17 play PCM verification vs halve_block(). */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec.h"
#include "halve.h"
#include "osos-2.0.5.h"
#include "rate.h"
#include "rv_api.h"
#include "sm1.h"
#include "rv_debug.h"

/* Stubs for Apple / RVX symbols referenced by decode.c and rate.c. */
rv_extension_handle codec_self;
uint32_t Audio_CurrentStreamId;

uint8_t AudioOutputQueue[64];

uint32_t Clock_GetMicroseconds(void)
{
    return 0;
}

uint32_t CpuSpeed_level, CpuSpeed_state[6];

uint32_t CpuSpeed_Boost(uint32_t hold)
{
    (void)hold;
    return 0;
}

uint32_t CpuSpeed_Apply(void)
{
    return 0;
}

rv_trace_probe volatile *rv_debug_trace_slot(void)
{
    return 0;
}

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

uint32_t rv_log_write(rv_extension_handle self, uint32_t level, const char *format, ...)
{
    (void)self;
    (void)level;
    (void)format;
    return 0;
}

uint32_t rv_irq_save(void)
{
    return 0;
}

void rv_irq_restore(uint32_t state)
{
    (void)state;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
                      uint32_t f)
{
    (void)next;
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    return 0;
}

static unsigned waits, empty_fetches, releases;

void Scheduler_YieldOrDelay(uint32_t ms)
{
    assert(ms == 10);
    ++waits;
}

void *StreamController_Get(void)
{
    return (void *)1;
}

static struct {
    const uint8_t *data;
    uint32_t total_bytes;
    uint32_t offset;
    uint32_t chunk_bytes;
} mock_stream;

int StreamController_FetchFrame(void *controller, uint32_t id, int track, uint32_t unused,
                                uint32_t *bytes, void **data, uint32_t *ms, uint32_t *flags)
{
    (void)controller;
    (void)id;
    (void)track;
    (void)unused;
    *ms = 0;
    *flags = 0;
    if (empty_fetches) {
        *bytes = 0;
        *data = NULL;
        return --empty_fetches & 1;
    }
    if (mock_stream.offset >= mock_stream.total_bytes) {
        *bytes = 0;
        *data = 0;
        return 1;
    }
    uint32_t rem = mock_stream.total_bytes - mock_stream.offset;
    uint32_t take = rem < mock_stream.chunk_bytes ? rem : mock_stream.chunk_bytes;
    *bytes = take;
    *data = (void *)(mock_stream.data + mock_stream.offset);
    mock_stream.offset += take;
    return 0;
}

int StreamController_ReleaseFrame(void *controller, uint32_t id, int track)
{
    ++releases;
    (void)controller;
    (void)id;
    (void)track;
    return 0;
}

int stream_lookup(uint32_t id, const struct codec **codec, struct codec_format *format,
                  const void **framer)
{
    (void)id;
    (void)codec;
    (void)format;
    (void)framer;
    return 0;
}

void stream_unhold(uint32_t id)
{
    (void)id;
}

int stream_take_seek(uint32_t id, uint64_t *start, uint64_t *target)
{
    (void)id;
    (void)start;
    (void)target;
    return 0;
}

int stream_pcm_order(uint32_t id)
{
    (void)id;
    return 0;
}

const struct codec_sm1_decoder *codec_sm1_for(const struct codec *codec)
{
    (void)codec;
    return 0;
}

codec_interleaved_decoder decoder_interleaved_for(const struct codec *codec)
{
    (void)codec;
    return 0;
}

codec_pcm16_decoder decoder_pcm16_for(const struct codec *codec)
{
    (void)codec;
    return 0;
}

uint32_t sm1_advance_noise(uint32_t seed, uint32_t steps)
{
    uint32_t a = 1664525u, c = 1013904223u;
    while (steps) {
        if (steps & 1)
            seed = seed * a + c;
        c *= a + 1;
        a *= a;
        steps >>= 1;
    }
    return seed;
}

#include "../decode.c"

struct sm1_pcm *sm1_pcm_hold(void)
{
    return 0;
}

void sm1_pcm_release(void)
{
}

static _Alignas(32) union sm1_packet test_packet;
static uint8_t test_stash[SM1_FRAMES * 6];

static void test_delayed_first_frame(void)
{
    const uint8_t sample[] = {42};
    const uint8_t *chunk;
    uint32_t bytes, flags;
    struct decoder d = {.stream_id = 7};
    native_id = d.stream_id;
    mock_stream.data = sample;
    mock_stream.total_bytes = mock_stream.chunk_bytes = 1;
    mock_stream.offset = 0;
    waits = releases = 0;
    empty_fetches = 2;
    assert(fetch(&d, &chunk, &bytes, &flags) && *chunk == 42);
    assert(waits == 2 && releases == 1);
    release(&d);
    assert(!fetch(&d, &chunk, &bytes, &flags) && waits == 2);

    d.mark_seek = 1;
    mock_stream.offset = 0;
    empty_fetches = 2;
    assert(fetch(&d, &chunk, &bytes, &flags) && *chunk == 42);
    assert(waits == 4 && releases == 3);
    release(&d);
    assert(!fetch(&d, &chunk, &bytes, &flags) && waits == 10);
    native_id = UINT32_MAX;
    assert(!fetch(&d, &chunk, &bytes, &flags) && waits == 10);
}

/* Synthetic stereo PCM decoder that unpacks 24-bit LE stereo frames from chunks. */
struct mock_dec {
    int32_t left[1024];
    int32_t right[1024];
};

static int mock_decode(void *state, const uint8_t *chunk, uint32_t bytes, int32_t **planes,
                       int *more)
{
    struct mock_dec *m = state;
    *more = 0;
    uint32_t n = bytes / 6u;
    assert(bytes % 6u == 0 && n <= 1024);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *p = chunk + i * 6u;
        int32_t l = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
        int32_t r = (int32_t)((uint32_t)p[3] | ((uint32_t)p[4] << 8) | ((uint32_t)p[5] << 16));
        if (l & 0x800000)
            l -= 0x1000000;
        if (r & 0x800000)
            r -= 0x1000000;
        m->left[i] = l;
        m->right[i] = r;
    }
    planes[0] = m->left;
    planes[1] = m->right;
    return (int)n;
}

static void mock_reset(void *state, uint64_t start)
{
    (void)state;
    (void)start;
}

static void mock_stop(void *state)
{
    (void)state;
}

static const struct codec mock_codec = {
    .decoder = {0, mock_decode, mock_reset, mock_stop},
};

static void fill_le24_wave(uint8_t *buf, uint32_t frames)
{
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = (int32_t)((i * 1973u) & 0x7ffffu) - 0x40000;
        int32_t r = (int32_t)(((frames - i) * 1429u) & 0x7ffffu) - 0x40000;
        put_le24(buf + i * 6u, l);
        put_le24(buf + i * 6u + 3u, r);
    }
}

static void write_ref_pcm(const char *path, const uint8_t *src, uint32_t in_frames,
                          uint32_t expected_out)
{
    int32_t *in_l = calloc(in_frames + 2u * HALVE_REACH + 4u, sizeof(int32_t));
    int32_t *in_r = calloc(in_frames + 2u * HALVE_REACH + 4u, sizeof(int32_t));
    int32_t *out_l = calloc(expected_out ? expected_out : 1u, sizeof(int32_t));
    int32_t *out_r = calloc(expected_out ? expected_out : 1u, sizeof(int32_t));
    assert(in_l && in_r && out_l && out_r);
    for (uint32_t i = 0; i < in_frames; ++i) {
        const uint8_t *p = src + i * 6u;
        int32_t l = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
        int32_t r = (int32_t)((uint32_t)p[3] | ((uint32_t)p[4] << 8) | ((uint32_t)p[5] << 16));
        if (l & 0x800000)
            l -= 0x1000000;
        if (r & 0x800000)
            r -= 0x1000000;
        in_l[HALVE_REACH + i] = l;
        in_r[HALVE_REACH + i] = r;
    }
    halve_block(in_l, out_l, expected_out);
    halve_block(in_r, out_r, expected_out);
    FILE *fp = fopen(path, "wb");
    assert(fp);
    for (uint32_t i = 0; i < expected_out; ++i) {
        int32_t sl = (out_l[i] + 128) >> 8;
        int32_t sr = (out_r[i] + 128) >> 8;
        if (sl > 32767)
            sl = 32767;
        if (sl < -32768)
            sl = -32768;
        if (sr > 32767)
            sr = 32767;
        if (sr < -32768)
            sr = -32768;
        int16_t pair[2] = {(int16_t)sl, (int16_t)sr};
        assert(fwrite(pair, sizeof pair, 1, fp) == 1);
    }
    fclose(fp);
    free(in_l);
    free(in_r);
    free(out_l);
    free(out_r);
}

static uint32_t run_case(int is_raw, uint64_t declared_frames, uint32_t actual_frames,
                         uint32_t per_read, uint32_t chunk_frames, uint64_t target_frame,
                         const char *pkt_path, const char *ref_path)
{
    uint8_t *buf = calloc(actual_frames ? actual_frames : 1u, 6u);
    assert(buf);
    fill_le24_wave(buf, actual_frames);

    mock_stream.data = buf;
    mock_stream.total_bytes = actual_frames * 6u;
    mock_stream.offset = 0;
    mock_stream.chunk_bytes = chunk_frames * 6u;

    struct mock_dec mdec;
    struct decoder d;
    memset(&d, 0, sizeof d);
    d.codec = &mock_codec;
    d.state = &mdec;
    d.format = (struct codec_format){
        .rate = 96000,
        .frames = declared_frames,
        .channels = 2,
        .depth = 24,
        .bits = 24,
        .chunk_frames_max = chunk_frames,
    };
    d.rate.stages = 1;
    d.per_read = per_read;
    d.shift = 8;
    d.dither = 0;
    d.sm1_fir = 1;
    d.packet = &test_packet;
    d.stash = test_stash;
    d.target = target_frame;
    d.stream_id = 1;
    native_id = 1;
    raw_order = is_raw ? 2 : 0; /* 2 = LE24 raw */
    raw_pending = raw_used = 0;

    FILE *pkt_fp = pkt_path ? fopen(pkt_path, "wb") : 0;
    assert(!pkt_path || pkt_fp);

    uint32_t total_out = 0;
    uint32_t packets = 0;
    for (;;) {
        uint32_t bytes = 0;
        uint8_t *pkt = 0;
        uint32_t got = make_pcm_packet(&d, &bytes, &pkt);
        if (!got) {
            assert(d.ended);
            break;
        }
        assert(bytes > SM1_HEADER && bytes <= SM1_PACKET_MAX);
        if (is_raw && pkt_fp) {
            /* Undithered LE24 for deterministic PCM comparison in x17. */
            pkt[2] = 17;
        }
        if (pkt_fp) {
            assert(fwrite(&bytes, sizeof bytes, 1, pkt_fp) == 1);
            assert(fwrite(pkt, 1, bytes, pkt_fp) == bytes);
        }
        d.position += got;
        total_out += got;
        ++packets;
        /* Guard against infinite zero-padding loops. */
        assert(packets < 4096);
    }

    if (pkt_fp)
        fclose(pkt_fp);
    if (ref_path)
        write_ref_pcm(ref_path, buf, actual_frames, total_out);
    free(buf);
    return total_out;
}

static int mock_mono(void *state, const uint8_t *chunk, uint32_t bytes,
                     const int16_t **pcm, int *more)
{
    (void)state;
    *pcm = (const int16_t *)(const void *)chunk;
    *more = 0;
    return (int)(bytes / 2);
}

static void test_mono_packet(void)
{
    const int16_t samples[] = {-32768, 0, 32767, 55, -66};
    struct decoder d = {
        .packet = &test_packet,
        .stash = test_stash,
        .format = {.frames = 5, .channels = 1, .rate = 48000, .depth = 16, .bits = 16},
        .decode_pcm16 = mock_mono,
        .per_read = 4,
    };
    mock_stream.data = (const uint8_t *)samples;
    mock_stream.total_bytes = sizeof samples;
    mock_stream.offset = 0;
    mock_stream.chunk_bytes = 6;
    uint8_t *packet;
    uint32_t bytes;
    assert(make_pcm_packet(&d, &bytes, &packet) == 4);
    assert(packet[1] == 8 && packet[2] == SM1_MONO16 && bytes == SM1_HEADER + 8);
    assert(!memcmp(packet + SM1_HEADER, samples, 8));
    d.position += 4;
    assert(make_pcm_packet(&d, &bytes, &packet) == 1);
    assert(packet[1] == 2 && bytes == SM1_HEADER + 2);
    assert(!memcmp(packet + SM1_HEADER, samples + 4, 2));
}

static int mock_wide(void *state, const uint8_t *chunk, uint32_t bytes,
                     const int32_t **pcm, int *more)
{
    (void)state;
    *pcm = (const int32_t *)(const void *)chunk;
    *more = 0;
    return (int)(bytes / 8);
}

static void test_wide_packet(void)
{
    int32_t input[2 * 1030];
    for (unsigned i = 0; i < 2 * 1030; ++i)
        input[i] = (int32_t)i * 501911 - 500000000;
    struct decoder d = {
        .packet = &test_packet,
        .stash = test_stash,
        .format = {.frames = 1029, .channels = 2, .rate = 48000, .depth = 29, .bits = 24},
        .decode_wide = mock_wide, .shift = 13, .dither = 1, .per_read = SM1_WIDE_FRAMES,
        .target = 3, .noise = 111,
    };
    mock_stream.data = (const uint8_t *)input;
    mock_stream.total_bytes = sizeof input;
    mock_stream.offset = 0;
    mock_stream.chunk_bytes = 1024 * 8;
    uint32_t seed = d.noise;
    for (unsigned pos = 3; pos < 1029;) {
        uint8_t *packet;
        uint32_t bytes;
        unsigned frames = make_pcm_packet(&d, &bytes, &packet);
        assert(frames == (pos == 1027 ? 2 : 512));
        assert(bytes == SM1_HEADER + 8 * frames && bytes <= SM1_PACKET_MAX);
        assert(packet[2] == (SM1_WIDE | SM1_DITHER | 13));
        assert(!memcmp(packet + SM1_HEADER, input + 2 * pos, frames * 8));
        seed = sm1_advance_noise(seed, 4 * frames);
        assert(d.noise == seed);
        d.position += frames;
        pos += frames;
    }
}

static void test_planar_packet(void)
{
    uint8_t input[42] = {0};
    for (unsigned i = 0; i < 7; ++i) {
        input[i * 6] = 10 + i;
        input[i * 6 + 3] = 20 + i;
    }
    for (unsigned ch = 1; ch <= 2; ++ch) {
        struct mock_dec state;
        struct decoder d = {
            .packet = &test_packet,
            .stash = test_stash,
            .codec = &mock_codec, .state = &state, .per_read = 4, .target = 1,
            .format = {.frames = 7, .channels = ch, .depth = 25, .bits = 16},
            .shift = 9, .rate = {.channels = ch},
        };
        mock_stream.data = input;
        mock_stream.total_bytes = sizeof input;
        mock_stream.chunk_bytes = 18;
        mock_stream.offset = 0;
        for (unsigned n = 4; n; n -= 2) {
            uint8_t *packet;
            uint32_t bytes;
            assert(make_pcm_packet(&d, &bytes, &packet) == n);
            assert(packet[2] == (ch == 1 ? SM1_SINGLE : SM1_PLANAR) + 9);
            assert(bytes == SM1_HEADER + n * ch * 4);
            for (unsigned c = 0; c < ch; ++c)
                for (unsigned i = 0; i < n; ++i)
                    assert(d.packet->wide.samples[c * n + i] ==
                           (int32_t)(10 * (c + 1) + i + d.position));
            d.position += n;
        }
    }
}

int main(int argc, char **argv)
{
    test_delayed_first_frame();
    test_mono_packet();
    test_wide_packet();
    test_planar_packet();
    const char *out_dir = argc > 1 ? argv[1] : 0;
    char pkt_a[512], ref_a[512], pkt_b[512], ref_b[512], pkt_c[512], ref_c[512];
    if (out_dir) {
        snprintf(pkt_a, sizeof pkt_a, "%s/raw_514.pkt", out_dir);
        snprintf(ref_a, sizeof ref_a, "%s/raw_514.ref", out_dir);
        snprintf(pkt_b, sizeof pkt_b, "%s/raw_610.pkt", out_dir);
        snprintf(ref_b, sizeof ref_b, "%s/raw_610.ref", out_dir);
        snprintf(pkt_c, sizeof pkt_c, "%s/trunc_1000.pkt", out_dir);
        snprintf(ref_c, sizeof ref_c, "%s/trunc_1000.ref", out_dir);
    }

    /* P2 #2: render_fir truncated high-rate track stops after draining the filter. */
    assert(run_case(0, 960000, 1000, SM1_FIR_FRAMES, 256, 0, out_dir ? pkt_c : 0,
                    out_dir ? ref_c : 0) == 500);
    assert(run_case(0, 960000, 0, SM1_FIR_FRAMES, 256, 0, 0, 0) == 0);
    assert(run_case(0, 960000, 1, SM1_FIR_FRAMES, 256, 0, 0, 0) == 1);
    assert(run_case(0, 960000, 2, SM1_FIR_FRAMES, 256, 0, 0, 0) == 1);
    assert(run_case(0, 960000, 3, SM1_FIR_FRAMES, 256, 0, 0, 0) == 2);
    assert(run_case(0, 960000, 608, SM1_FIR_FRAMES, 256, 0, 0, 0) == 304);
    assert(run_case(0, 960000, 609, SM1_FIR_FRAMES, 256, 0, 0, 0) == 305);
    assert(run_case(0, 960000, 610, SM1_FIR_FRAMES, 256, 0, 0, 0) == 305);
    assert(run_case(0, 960000, 611, SM1_FIR_FRAMES, 256, 0, 0, 0) == 306);
    assert(run_case(0, 960000, 20, SM1_FIR_FRAMES, 256, 100, 0, 0) == 0);

    /* P2 #3: raw_packet_fir drains filter tail when EOF lands during lookahead. */
    assert(run_case(1, 514, 514, 256, 512, 0, out_dir ? pkt_a : 0, out_dir ? ref_a : 0) == 257);
    assert(run_case(1, 513, 513, 256, 512, 0, 0, 0) == 257);
    assert(run_case(1, 610, 610, SM1_FIR_FRAMES, 512, 0, out_dir ? pkt_b : 0,
                    out_dir ? ref_b : 0) == 305);
    assert(run_case(1, 608, 608, SM1_FIR_FRAMES, 512, 0, 0, 0) == 304);
    assert(run_case(1, 960000, 514, 256, 512, 0, 0, 0) == 257);
    assert(run_case(1, 960000, 0, 256, 512, 0, 0, 0) == 0);

    return 0;
}
