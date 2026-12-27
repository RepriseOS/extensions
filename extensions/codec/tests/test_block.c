/* SPDX-License-Identifier: GPL-3.0-only */
#include "block.h"
#include <assert.h>
#include <stddef.h>

static uint32_t read_bytes(void *ctx, uint64_t pos, void *out, uint32_t bytes)
{
    if (ctx)
        *(uint8_t *)ctx = MediaStream_StopRequested;
    (void)pos;
    (void)out;
    return bytes;
}

struct short_read {
    uint64_t offset;
    unsigned calls, failures;
    uint8_t stop, cancel;
};

static uint32_t read_short(void *ctx, uint64_t pos, void *out, uint32_t bytes)
{
    struct short_read *r = ctx;
    assert(pos == r->offset && bytes == 32768);
    if (++r->calls <= r->failures) {
        if (r->cancel)
            r->stop = MediaStream_StopRequested;
        return bytes / 2;
    }
    *(uint8_t *)out = 42;
    return bytes;
}

static int next(void *ctx, uint8_t *data, uint32_t bytes, uint64_t pos,
                struct codec_chunk *c)
{
    (void)ctx;
    (void)data;
    if (bytes < 4096)
        return 0;
    *c = (struct codec_chunk){
        .bytes = 4096, .consumed = 4096, .frame = pos, .frames = 4096};
    return 1;
}

int main(void)
{
    assert(block_reservation(0) == 4);
    assert(block_reservation(3 * MediaStream_BlockBytes - 1) == 4);
    assert(block_reservation(3 * MediaStream_BlockBytes) == 5);
    assert(block_reservation(6 * MediaStream_BlockBytes) == 9);
    assert(block_reservation(UINT32_MAX) == 9363);

    static uint32_t storage[MediaStream_BlockBytes / 4];
    uint8_t *p = (void *)storage;
    const struct codec_framer framer = {.next = next};
    struct block_input in = {.read = read_bytes,
                             .framer = &framer,
                             .size = 4000000,
                             .first_bytes = 32768,
                             .rate = 96000,
                             .first = 1};
    uint8_t stop = 0;
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position == 32768 && !in.first && in.refill_groups == 2);
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position == 32768 + 131072 && in.refill_groups == 4);
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position == 32768 + 131072 + 262144 && !in.refill_groups);
    uint64_t pos = in.position;
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position > pos + 6 * WAVParser_ReadGroupBytes);

    in.first = 1;
    in.rate = 44100;
    pos = in.position;
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position == pos + 32768 && !in.first && in.refill_groups == 2);
    in.context = &stop;
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Stopped);
    assert(in.position == pos + 32768 && in.refill_groups == 2);
    stop = 0;
    in.context = NULL;
    assert(block_fill(&in, p, sizeof storage, &stop) == MediaParserResult_Ok);
    assert(in.position == pos + 32768 + 131072 && !in.refill_groups);
    struct short_read read = {.offset = in.position, .failures = 1};
    in.context = &read;
    in.read = read_short;
    in.first = 1;
    assert(block_fill(&in, p, sizeof storage, &read.stop) == MediaParserResult_Ok);
    assert(read.calls == 2 && p[0] == 42 && in.position == read.offset + 32768);
    in.first = 1;
    read = (struct short_read){.offset = in.position, .failures = 2};
    assert(block_fill(&in, p, sizeof storage, &read.stop) == MediaParserResult_Failed);
    assert(read.calls == 2 && in.position == read.offset && in.first);
    read = (struct short_read){.offset = in.position, .failures = 1, .cancel = 1};
    assert(block_fill(&in, p, sizeof storage, &read.stop) == MediaParserResult_Stopped);
    assert(read.calls == 1 && in.position == read.offset && in.first);
    return 0;
}
