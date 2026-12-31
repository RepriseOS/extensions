/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"
#include "osos-2.0.5.h"

void sha1_init(struct sha1 *s)
{
    Sha1_Init(s);
}

/* data NULL feeds len zero bytes */
void sha1_upd(struct sha1 *s, const void *data, uint32_t len)
{
    static const uint8_t zeros[64];

    if (data != NULL) {
        Sha1_Update(s, data, len);
        return;
    }
    while (len) {
        uint32_t n = len < sizeof(zeros) ? len : sizeof(zeros);
        Sha1_Update(s, zeros, n);
        len -= n;
    }
}

void sha1_fin(struct sha1 *s, uint8_t out[20])
{
    Sha1_Final(out, s);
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
        y[4 * i] = ITunesDB_HashKeyTables[hi];
        y[4 * i + 1] = ITunesDB_HashKeyTables[256 + hi];
        y[4 * i + 2] = ITunesDB_HashKeyTables[lo];
        y[4 * i + 3] = ITunesDB_HashKeyTables[256 + lo];
    }

    sha1_init(&s);
    sha1_upd(&s, ITunesDB_HashKeyPrefix, sizeof(ITunesDB_HashKeyPrefix));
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
