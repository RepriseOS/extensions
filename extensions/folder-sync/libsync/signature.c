/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

#include "../tables.h"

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

void sha1_init(struct sha1 *s)
{
    s->h[0] = 0x67452301;
    s->h[1] = 0xefcdab89;
    s->h[2] = 0x98badcfe;
    s->h[3] = 0x10325476;
    s->h[4] = 0xc3d2e1f0;
    s->n = 0;
}

/* data NULL feeds len zero bytes */
void sha1_upd(struct sha1 *s, const void *data, uint32_t len)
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

void sha1_fin(struct sha1 *s, uint8_t out[20])
{
    uint64_t bits = s->n * 8;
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

static uint32_t gcd(uint32_t a, uint32_t b)
{
    while (b) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }

    return a;
}

void h58_init(struct h58_ctx *c, const uint8_t fwid[8])
{
    uint8_t y[16], pad[64];
    struct sha1 s;
    int i;

    for (i = 0; i < 4; ++i) {
        uint32_t a = fwid[2 * i], b = fwid[2 * i + 1];
        uint32_t l = (a && b) ? a * b / gcd(a, b) : 1, hi = (l >> 8) & 0xff, lo = l & 0xff;
        y[4 * i] = h58_t1[hi];
        y[4 * i + 1] = h58_t2[hi];
        y[4 * i + 2] = h58_t1[lo];
        y[4 * i + 3] = h58_t2[lo];
    }

    sha1_init(&s);
    sha1_upd(&s, h58_fixed, sizeof(h58_fixed));
    sha1_upd(&s, y, 16);
    memset(c->k, 0, sizeof(c->k));
    sha1_fin(&s, c->k);
    /* HMAC-SHA1 of the image with 0x18..0x1f, 0x32..0x45 and the signature (0x58..0x6b) zeroed,
     * and 0x30 set to 1 */
    for (i = 0; i < 64; ++i) {
        pad[i] = c->k[i] ^ 0x36;
    }

    sha1_init(&c->s);
    sha1_upd(&c->s, pad, 64);
}

void h58_upd(struct h58_ctx *c, uint32_t pos, const void *data, uint32_t len)
{
    const uint8_t *p = data;

    if (!len) {
        return;
    }
    if (pos < 0x6c) {
        uint32_t k = 0x6c - pos;
        uint8_t hb[0x6c];

        if (k > len) {
            k = len;
        }

        for (uint32_t i = 0; i < k; ++i) {
            uint32_t o = pos + i;
            if ((o >= 0x18 && o < 0x20) || (o >= 0x32 && o < 0x46) || (o >= 0x58 && o < 0x6c)) {
                hb[i] = 0;
            } else if (o == 0x30) {
                hb[i] = 1;
            } else if (o == 0x31) {
                hb[i] = 0;
            } else {
                hb[i] = p != NULL ? p[i] : 0;
            }
        }
        sha1_upd(&c->s, hb, k);
        if (p != NULL) {
            p += k;
        }
        len -= k;
    }
    if (len) {
        sha1_upd(&c->s, p, len);
    }
}

void h58_fin(struct h58_ctx *c, uint8_t out[20])
{
    uint8_t pad[64], inner[20];
    struct sha1 s;
    int i;

    sha1_fin(&c->s, inner);

    for (i = 0; i < 64; ++i) {
        pad[i] = c->k[i] ^ 0x5c;
    }

    sha1_init(&s);
    sha1_upd(&s, pad, 64);
    sha1_upd(&s, inner, 20);
    sha1_fin(&s, out);
}

void ls_hash58(const uint8_t fwid[8], const uint8_t *db, uint32_t len, uint8_t out[20])
{
    struct h58_ctx c;

    h58_init(&c, fwid);
    h58_upd(&c, 0, db, len);
    h58_fin(&c, out);
}

void new_dbid(uint8_t out[8])
{
    uint8_t c[4], d[20];
    struct sha1 s;

    write_le32(c, ls_state.id_counter++);
    sha1_init(&s);
    sha1_upd(&s, ls_state.id_seed, 8);
    sha1_upd(&s, c, 4);
    sha1_fin(&s, d);
    memcpy(out, d, 8);
}
