/* SPDX-License-Identifier: GPL-3.0-only */
/* The firmware's SHA-1 and character composition for the host tests. */
#include "osos-2.0.5.h"
#include <stdint.h>
#include <string.h>

struct sha1 {
    uint32_t h[5], n;
    uint8_t b[64];
};
_Static_assert(sizeof(struct sha1) <= 0x60, "context");

static uint32_t rol(uint32_t x, int s)
{
    return x << s | x >> (32 - s);
}

/* One round. `e` takes the result and the caller passes the words in turn. */
#define ROUND(a, b, c, d, e, f, k, w)     \
    do {                                  \
        e += rol(a, 5) + (f) + (k) + (w); \
        b = rol(b, 30);                   \
    } while (0)
#define FIVE(F, k)                                     \
    do {                                               \
        ROUND(a, b, c, d, e, F(b, c, d), k, w[i]);     \
        ROUND(e, a, b, c, d, F(a, b, c), k, w[i + 1]); \
        ROUND(d, e, a, b, c, F(e, a, b), k, w[i + 2]); \
        ROUND(c, d, e, a, b, F(d, e, a), k, w[i + 3]); \
        ROUND(b, c, d, e, a, F(c, d, e), k, w[i + 4]); \
    } while (0)
#define CHOOSE(b, c, d) (((c ^ d) & b) ^ d)
#define PARITY(b, c, d) (b ^ c ^ d)
#define MAJORITY(b, c, d) ((b & c) + ((b ^ c) & d))

static void sha1_blk(uint32_t *h, const uint8_t *p)
{
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    int i;

    for (i = 0; i < 16; ++i) {
        w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (; i < 80; ++i) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    for (i = 0; i < 20; i += 5) {
        FIVE(CHOOSE, 0x5a827999);
    }
    for (; i < 40; i += 5) {
        FIVE(PARITY, 0x6ed9eba1);
    }
    for (; i < 60; i += 5) {
        FIVE(MAJORITY, 0x8f1bbcdc);
    }
    for (; i < 80; i += 5) {
        FIVE(PARITY, 0xca62c1d6);
    }

    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

static void sha1_init(struct sha1 *s)
{
    s->h[0] = 0x67452301;
    s->h[1] = 0xefcdab89;
    s->h[2] = 0x98badcfe;
    s->h[3] = 0x10325476;
    s->h[4] = 0xc3d2e1f0;
    s->n = 0;
}

/* data NULL feeds len zero bytes */
static void sha1_upd(struct sha1 *s, const void *data, uint32_t len)
{
    const uint8_t *p = data;

    while (len) {
        uint32_t k = (uint32_t)(s->n & 63), c = 64 - k;

        if (c > len) {
            c = len;
        }
        if (!k && c == 64 && p != NULL) {
            sha1_blk(s->h, p);
        } else {
            if (p != NULL) {
                memcpy(s->b + k, p, c);
            } else {
                memset(s->b + k, 0, c);
            }
            if (k + c == 64) {
                sha1_blk(s->h, s->b);
            }
        }
        s->n += c;
        len -= c;
        if (p != NULL) {
            p += c;
        }
    }
}

static void sha1_fin(struct sha1 *s, uint8_t out[20])
{
    uint64_t bits = (uint64_t)s->n * 8;
    uint8_t pad = 0x80, len[8];
    int i;

    sha1_upd(s, &pad, 1);
    sha1_upd(s, NULL, (uint32_t)((120 - (s->n & 63)) & 63));

    for (i = 0; i < 8; ++i) {
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    }

    sha1_upd(s, len, 8);

    for (i = 0; i < 20; ++i) {
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
    }
}

/* Written by run.py: base, combining mark, composed. */
static const uint16_t composed[][3] = {
#include "composed.inc"
};

uint32_t Unicode_ComposePair(uint32_t base, uint32_t mark)
{
    for (size_t i = 0; i < sizeof composed / sizeof *composed; i++)
        if (composed[i][0] == base && composed[i][1] == mark)
            return composed[i][2];
    return 0;
}

int Sha1_Init(void *context) { sha1_init(context); return 1; }
int Sha1_Update(void *context, const void *data, uint32_t bytes) { sha1_upd(context, data, bytes); return 1; }
int Sha1_Final(uint8_t *digest, void *context) { sha1_fin(context, digest); return 1; }
