// SPDX-License-Identifier: GPL-3.0-only
/* From RevisionOS Car Audio by 0xAu (aurelian-th/ipod-things e2ced6c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "control.h"

struct seen {
    uint16_t ids[4];
    unsigned count;
};

static void check_message(void *arg, const struct iap2_control_message *message)
{
    struct seen *seen = arg;
    assert(seen->count < sizeof(seen->ids) / sizeof(seen->ids[0]));
    seen->ids[seen->count++] = message->id;
    if (message->id == 0x1d01) {
        const uint8_t *cursor = message->parameters;
        size_t remaining = message->parameters_len;
        struct iap2_control_param param;
        assert(iap2_control_next_param(&cursor, &remaining, &param) == IAP2_STATUS_OK);
        assert(param.id == 3 && param.len == 3);
        assert(memcmp(param.data, "ABC", 3) == 0);
        assert(iap2_control_next_param(&cursor, &remaining, &param) == IAP2_STATUS_OK);
        assert(param.id == 3 && param.len == 0);
        assert(iap2_control_next_param(&cursor, &remaining, &param) == IAP2_STATUS_UNCLAIMED);
    } else {
        assert(message->parameters_len == 0);
    }
}

static void test_stream(void)
{
    static const uint8_t wire[] = {
        0x40, 0x40, 0, 17, 0x1d, 1,
        0, 7, 0, 3, 'A', 'B', 'C',
        0, 4, 0, 3,
        0x40, 0x40, 0, 6, 0x1d, 2,
    };
    uint8_t storage[32];
    for (size_t split = 0; split <= sizeof(wire); split++) {
        struct iap2_control_stream stream;
        struct seen seen = {0};
        iap2_control_stream_init(&stream, storage, sizeof(storage));
        iap2_status_t expected = (split == 0 || split == 17 || split == sizeof(wire))
            ? IAP2_STATUS_OK : IAP2_STATUS_IN_PROGRESS;
        assert(iap2_control_feed(&stream, wire, split, check_message, &seen) == expected);
        assert(iap2_control_feed(&stream, wire + split, sizeof(wire) - split,
                                 check_message, &seen) == IAP2_STATUS_OK);
        assert(seen.count == 2 && seen.ids[0] == 0x1d01 && seen.ids[1] == 0x1d02);
    }
}

static void test_bad_lengths(void)
{
    static const uint8_t too_large[] = {0x40, 0x40, 0, 64, 1, 2};
    static const uint8_t wrong_tlv[] = {0x40, 0x40, 0, 10, 1, 2, 0, 3, 0, 1};
    static const uint8_t good[] = {0x40, 0x40, 0, 6, 1, 2};
    struct iap2_control_stream stream;
    struct seen seen = {0};
    uint8_t storage[16];

    iap2_control_stream_init(&stream, storage, sizeof(storage));
    assert(iap2_control_feed(&stream, too_large, sizeof(too_large),
                             check_message, &seen) == IAP2_STATUS_IN_PROGRESS);
    /* The rest of the long message goes by unread. */
    uint8_t rest[64 - sizeof(too_large)];
    memset(rest, 0x40, sizeof(rest));
    assert(iap2_control_feed(&stream, rest, sizeof(rest), check_message, &seen) == IAP2_STATUS_OK);
    assert(seen.count == 0 && stream.used == 0);
    assert(iap2_control_feed(&stream, wrong_tlv, sizeof(wrong_tlv),
                             check_message, &seen) == IAP2_STATUS_MALFORMED);
    assert(seen.count == 0 && stream.used == 0);
    assert(iap2_control_feed(&stream, good, sizeof(good), check_message, &seen) == IAP2_STATUS_OK);
    assert(seen.count == 1 && seen.ids[0] == 0x0102);
}

struct grown {
    uint8_t block[512];
    unsigned releases;
    int allow;
    unsigned messages;
    size_t params_len;
    struct iap2_control_param params[4];
    unsigned param_count;
};

static uint8_t *grow_block(void *context, size_t bytes)
{
    struct grown *g = context;
    return (g->allow && bytes <= sizeof(g->block)) ? g->block : NULL;
}

static void release_block(void *context, uint8_t *block)
{
    struct grown *g = context;
    assert(block == g->block);
    g->releases++;
}

static int cut_0x1d01(void *context, uint16_t id)
{
    (void)context;
    return id == 0x1d01;
}

static void keep_message(void *arg, const struct iap2_control_message *message)
{
    struct grown *g = arg;
    if (message->id != 0x1d01)
        return;
    const uint8_t *cursor = message->parameters;
    size_t remaining = message->parameters_len;
    g->messages++;
    g->params_len = message->parameters_len;
    g->param_count = 0;
    while (g->param_count < 4 &&
           iap2_control_next_param(&cursor, &remaining, &g->params[g->param_count]) ==
               IAP2_STATUS_OK)
        g->param_count++;
}

/* 0x1d01 with 50 ids (param 0), a start index (param 1) and a name (param
 * 2), then a short message. */
static size_t long_wire(uint8_t *wire)
{
    size_t n = 6;
    wire[n++] = (4 + 400) >> 8;
    wire[n++] = (uint8_t)(4 + 400);
    wire[n++] = 0;
    wire[n++] = 0;
    for (int i = 0; i < 400; i++)
        wire[n++] = (uint8_t)i;
    static const uint8_t start[] = {0, 8, 0, 1, 0, 0, 0, 7};
    static const uint8_t name[] = {0, 9, 0, 2, 'L', 'i', 'b', 'r', 'y'};
    memcpy(wire + n, start, sizeof(start));
    n += sizeof(start);
    memcpy(wire + n, name, sizeof(name));
    n += sizeof(name);
    wire[0] = 0x40; wire[1] = 0x40; wire[2] = (uint8_t)(n >> 8); wire[3] = (uint8_t)n;
    wire[4] = 0x1d; wire[5] = 1;
    static const uint8_t next[] = {0x40, 0x40, 0, 6, 0x1d, 2};
    memcpy(wire + n, next, sizeof(next));
    return n + sizeof(next);
}

static void test_long_messages(void)
{
    uint8_t wire[512];
    size_t total = long_wire(wire);
    uint8_t storage[IAP2_CONTROL_CUT_MIN];

    for (int mode = 0; mode < 3; mode++) {
        for (size_t split = 1; split < total; split += 7) {
            struct grown g = {.allow = mode == 0};
            struct iap2_control_growth growth = {&g, grow_block, release_block,
                                                 mode == 1 ? cut_0x1d01 : NULL};
            struct iap2_control_stream stream;
            iap2_control_stream_init(&stream, storage, sizeof(storage));
            iap2_control_stream_set_growth(&stream, &growth);
            iap2_control_feed(&stream, wire, split, keep_message, &g);
            assert(iap2_control_feed(&stream, wire + split, total - split, keep_message, &g) ==
                   IAP2_STATUS_OK);
            assert(stream.storage == storage && stream.used == 0);
            if (mode == 0) {
                /* Grown: whole. */
                assert(g.releases == 1 && g.messages == 1 && g.param_count == 3);
                assert(g.params[0].len == 400 && g.params[0].data[399] == (uint8_t)399);
            } else if (mode == 1) {
                /* Cut: the ids end at the head, the start index and the name stay. */
                size_t head = sizeof(storage) - IAP2_CONTROL_CUT_TAIL;
                assert(g.releases == 0 && g.messages == 1 && g.param_count == 3);
                assert(g.params[0].id == 0 && g.params[0].len == head - 6 - 4);
                assert(g.params[0].data[0] == 0 && g.params[0].data[5] == 5);
                assert(g.params[1].id == 1 && g.params[1].len == 4 && g.params[1].data[3] == 7);
                assert(g.params[2].id == 2 && g.params[2].len == 5);
                assert(memcmp(g.params[2].data, "Libry", 5) == 0);
            } else {
                /* Skipped. */
                assert(g.messages == 0);
            }
        }
    }
}

static void test_encode(void)
{
    uint8_t buffer[16];
    uint8_t saved[16];
    size_t length = 0;
    memset(buffer, 0xa5, sizeof(buffer));
    assert(iap2_control_start(buffer, sizeof(buffer), 0xda02, &length) == IAP2_STATUS_OK);
    assert(iap2_control_append(buffer, sizeof(buffer), &length, 0, NULL, 0) == IAP2_STATUS_OK);
    assert(iap2_control_append(buffer, sizeof(buffer), &length, 1,
                               (const uint8_t *)"AB", 2) == IAP2_STATUS_OK);
    static const uint8_t expected[] = {
        0x40, 0x40, 0, 16, 0xda, 2, 0, 4, 0, 0, 0, 6, 0, 1, 'A', 'B',
    };
    assert(length == sizeof(expected));
    assert(memcmp(buffer, expected, length) == 0);
    memcpy(saved, buffer, sizeof(buffer));
    assert(iap2_control_append(buffer, sizeof(buffer), &length, 2, NULL, 0)
           == IAP2_STATUS_BUFFER_TOO_SMALL);
    assert(length == sizeof(expected) && memcmp(buffer, saved, length) == 0);
}

int main(void)
{
    test_stream();
    test_bad_lengths();
    test_long_messages();
    test_encode();
    puts("iAP2 control stream tests passed");
}
