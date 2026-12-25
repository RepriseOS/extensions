/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */
/* Incremental folder import and Classic iTunesDB writer. */
#include "libsync.h"
#include "../shared/utf8.h"
#include "covers.h"
#include "reader.h"
#include "tables.h"
#include <stdarg.h>

#ifdef __arm__
#include "rv_libc.h"
#define snprintf rv_format
#else
#include <string.h>
#include <stdio.h>
#endif
#define LS_MEMCPY   memcpy
#define LS_MEMSET   memset
#define LS_MEMCMP   memcmp
#define LS_STRLEN   strlen
#define LS_SNPRINTF snprintf

#define M4V_TYPE    0x4d345620u     /* 'M4V ', the TV episodes under /TV Shows */
#define MT_TVSHOW   0x40            /* mhit media type */
#define MAXFILES    32768
#define MAX_DB_SIZE (128u << 20)
#define MAXDE       16384           /* entries on the scan stack: one folder and its ancestors */
#define FCHUNK      512
#define MAXDEPTH    32
#define PATHMAX     1024
#define TAGLIM (1 << 20) /* maximum scratch for individual tag blocks */
#define MHIT_DEFLEN 0x270

/* Only this marker paired with an import root authorizes changes to a track. */
#define LS_MARK       0x258
#define LS_VER        4
#define LS_F_FNTITLE  1             /* title taken from the file name */
#define LS_F_NOALBUM  2
#define LS_F_NOARTIST 4
#define LS_F_NO_COVER 8
#define LS_F_ART_CHECKED 16 /* retry misses cached by the old tag reader once */
#define LS_F_TRACK_ART 32 /* cover selected per track, not inherited from a sibling */
#define LS_F_EMBEDDED 64

void ls_qsort(void *base, size_t n, size_t size,
              int (*cmp)(const void *, const void *))
{
    uint8_t *b = base, tmp[64];
    size_t start, end, root, child;
    if (n < 2 || size > sizeof tmp) return;
#define SWAP(x, y) do {                                      \
    LS_MEMCPY(tmp, b + (x) * size, size);                       \
    LS_MEMCPY(b + (x) * size, b + (y) * size, size);            \
    LS_MEMCPY(b + (y) * size, tmp, size);                       \
} while (0)
    for (start = n / 2; start > 0; ) {
        start--;
        for (root = start; ; ) {
            child = 2 * root + 1;
            if (child >= n) break;
            if (child + 1 < n && cmp(b + child * size, b + (child + 1) * size) < 0)
                child++;
            if (cmp(b + root * size, b + child * size) >= 0) break;
            SWAP(root, child);
            root = child;
        }
    }
    for (end = n - 1; end > 0; end--) {
        SWAP(0, end);
        for (root = 0; ; ) {
            child = 2 * root + 1;
            if (child >= end) break;
            if (child + 1 < end && cmp(b + child * size, b + (child + 1) * size) < 0)
                child++;
            if (cmp(b + root * size, b + child * size) >= 0) break;
            SWAP(root, child);
            root = child;
        }
    }
#undef SWAP
}

/* ---------------- bytes ---------------- */
static uint32_t g32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t g16(const uint8_t *p) { return p[0] | p[1] << 8; }
static void p32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void p16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static void p64(uint8_t *p, uint64_t v) { p32(p, (uint32_t)v); p32(p + 4, (uint32_t)(v >> 32)); }
static uint64_t g64(const uint8_t *p) { return (uint64_t)g32(p) | (uint64_t)g32(p + 4) << 32; }
static uint32_t mac_time(uint32_t t) { return t + LS_MAC_EPOCH; }
static int is_zero20(const uint8_t *p)
{
    for (int i = 0; i < 20; i++) if (p[i]) return 0;
    return 1;
}
static int g_unsigned_db;           /* input iTunesDB has all-zero hash58 (e.g. QEMU SHA1_ZERO=1) */

/* Logging is best effort. Log only while no directory lock is held: a line
 * may write the log to disk. */
static const char *stage;
static char skip_reason[160];
static int no_decoder;   /* the last probe found no enabled decoder */
/* Present while the last sync changed nothing. */
#define IDLE_MARK "/Reprise/Data/Extensions/folder-sync/last-sync-idle"


static void dir_failure(const char *path)
{
#ifdef __arm__
    int code;
    const char *reason = sync_dir_error(&code);
    if (code) ls_diagnostic("directory %s | %s code=%d", path, reason, code);
    else ls_diagnostic("directory %s | %s", path, reason);
#else
    ls_diagnostic("directory unavailable or unreadable %s", path);
#endif
}

/* ---------------- scratch memory ---------------- */
static uint8_t *m_base;
static size_t m_used, m_size, t_used;   /* bump allocation from the bottom, scan temporaries from the top */
static size_t peak, failed_request;
static int fits(size_t n)
{
    if (n > m_size - m_used - t_used) {
        failed_request = n;
        return 0;
    }
    if (m_used + t_used + n > peak) peak = m_used + t_used + n;
    return 1;
}

static void *amem(size_t n)
{
    n = (n + 7) & ~(size_t)7;
    if (!fits(n)) return NULL;
    void *p = m_base + m_used;
    m_used += n;
    return p;
}
/* released per folder by the scan */
static void *tmem(size_t n)
{
    n = (n + 7) & ~(size_t)7;
    if (!fits(n)) return NULL;
    t_used += n;
    return m_base + m_size - t_used;
}

static struct ls_result *R;
static int fail(const char *m)
{
    if (!R->msg[0])
        LS_SNPRINTF(R->msg, sizeof R->msg, "%s", m);
    return -1;
}
static int no_memory(void)
{
    R->error = LS_NO_MEMORY;
    return fail("out of memory");
}
#define NEW(p, n) do { if (!((p) = amem(n))) return no_memory(); } while (0)
#define TNEW(p, n) do { if (!((p) = tmem(n))) return no_memory(); } while (0)

/* ---------------- SHA-1 and hash58 ---------------- */
struct sha1 { uint32_t h[5]; uint64_t n; uint8_t b[64]; };
static uint32_t rol(uint32_t x, int s) { return x << s | x >> (32 - s); }
static void sha1_blk(uint32_t *h, const uint8_t *p)
{
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f, k, t;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (i = 0; i < 80; i++) {
        if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5a827999; }
        else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8f1bbcdc; }
        else             { f = b ^ c ^ d;                    k = 0xca62c1d6; }
        t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
static void sha1_init(struct sha1 *s)
{
    s->h[0] = 0x67452301; s->h[1] = 0xefcdab89; s->h[2] = 0x98badcfe;
    s->h[3] = 0x10325476; s->h[4] = 0xc3d2e1f0; s->n = 0;
}
/* data NULL feeds len zero bytes */
static void sha1_upd(struct sha1 *s, const void *data, uint32_t len)
{
    const uint8_t *p = data;
    while (len) {
        uint32_t k = (uint32_t)(s->n & 63), c = 64 - k;
        if (c > len)
            c = len;
        if (!k && c == 64 && p) {
            sha1_blk(s->h, p);
        } else {
            if (p) LS_MEMCPY(s->b + k, p, c);
            else   LS_MEMSET(s->b + k, 0, c);
            if (k + c == 64)
                sha1_blk(s->h, s->b);
        }
        s->n += c;
        len -= c;
        if (p)
            p += c;
    }
}
static void sha1_fin(struct sha1 *s, uint8_t out[20])
{
    uint64_t bits = s->n * 8;
    uint8_t pad = 0x80, len[8];
    int i;
    sha1_upd(s, &pad, 1);
    sha1_upd(s, NULL, (uint32_t)((120 - (s->n & 63)) & 63));
    for (i = 0; i < 8; i++)
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_upd(s, len, 8);
    for (i = 0; i < 20; i++)
        out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

static uint32_t gcd(uint32_t a, uint32_t b) { while (b) { uint32_t t = a % b; a = b; b = t; } return a; }

struct h58_ctx { uint8_t k[64]; struct sha1 s; };
static void h58_init(struct h58_ctx *c, const uint8_t fwid[8])
{
    uint8_t y[16], pad[64];
    struct sha1 s;
    int i;
    for (i = 0; i < 4; i++) {
        uint32_t a = fwid[2 * i], b = fwid[2 * i + 1];
        uint32_t l = (a && b) ? a * b / gcd(a, b) : 1, hi = (l >> 8) & 0xff, lo = l & 0xff;
        y[4 * i] = h58_t1[hi]; y[4 * i + 1] = h58_t2[hi];
        y[4 * i + 2] = h58_t1[lo]; y[4 * i + 3] = h58_t2[lo];
    }
    sha1_init(&s);
    sha1_upd(&s, h58_fixed, sizeof h58_fixed);
    sha1_upd(&s, y, 16);
    LS_MEMSET(c->k, 0, sizeof c->k);
    sha1_fin(&s, c->k);
    /* HMAC-SHA1 of the image with 0x18..0x1f, 0x32..0x45 and the signature (0x58..0x6b) zeroed,
       and 0x30 set to 1 */
    for (i = 0; i < 64; i++) pad[i] = c->k[i] ^ 0x36;
    sha1_init(&c->s);
    sha1_upd(&c->s, pad, 64);
}
static void h58_upd(struct h58_ctx *c, uint32_t pos, const void *data, uint32_t len)
{
    const uint8_t *p = data;
    if (!len) return;
    if (pos < 0x6c) {
        uint32_t k = 0x6c - pos;
        uint8_t hb[0x6c];
        if (k > len) k = len;
        for (uint32_t i = 0; i < k; i++) {
            uint32_t o = pos + i;
            if ((o >= 0x18 && o < 0x20) || (o >= 0x32 && o < 0x46) || (o >= 0x58 && o < 0x6c))
                hb[i] = 0;
            else if (o == 0x30)
                hb[i] = 1;
            else if (o == 0x31)
                hb[i] = 0;
            else
                hb[i] = p ? p[i] : 0;
        }
        sha1_upd(&c->s, hb, k);
        if (p) p += k;
        len -= k;
    }
    if (len)
        sha1_upd(&c->s, p, len);
}
static void h58_fin(struct h58_ctx *c, uint8_t out[20])
{
    uint8_t pad[64], inner[20];
    struct sha1 s;
    int i;
    sha1_fin(&c->s, inner);
    for (i = 0; i < 64; i++) pad[i] = c->k[i] ^ 0x5c;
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

/* New dbids: SHA-1 of the seed and a counter (flacsync.py uses random.getrandbits). */
static uint8_t r_seed[8];
static uint32_t r_ctr;
static void rnd8(uint8_t out[8])
{
    uint8_t c[4], d[20];
    struct sha1 s;
    p32(c, r_ctr++);
    sha1_init(&s);
    sha1_upd(&s, r_seed, 8);
    sha1_upd(&s, c, 4);
    sha1_fin(&s, d);
    LS_MEMCPY(out, d, 8);
}

/* ---------------- text ---------------- */
/* FAT short entries have no code page field. Use the DOS default only
 * for 8.3 names that are not already valid native UTF-8. */
static const uint16_t dos437[] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7,
    0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
    0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9,
    0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
    0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba,
    0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
    0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
    0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f,
    0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
    0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
    0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
    0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248,
    0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0,
};

/* Keep native short names intact for disk access. Decode only the library text. */
static int fat_names;
static unsigned filename_next(const uint8_t *s, size_t n, uint32_t *cp)
{
    unsigned k = utf8_next(s, n, cp);
    if (fat_names && *cp == 0xfffd && !(k == 3 && !LS_MEMCMP(s, "\xef\xbf\xbd", 3))) {
        *cp = dos437[*s - 128];
        return 1;
    }
    return k;
}

/* UTF-8 to UTF-16LE, '/' to ':' if colon. out NULL only counts. Returns bytes. */
static uint32_t u8to16(const uint8_t *s, int n, uint8_t *out, int colon)
{
    uint32_t w = 0, cp;
    while (n > 0) {
        int k = colon ? filename_next(s, n, &cp) : utf8_next(s, n, &cp);
        s += k; n -= k;
        if (colon && cp == '/')
            cp = ':';
        if (cp >= 0x10000) {
            cp -= 0x10000;
            if (out) { p16(out + w, 0xd800 | cp >> 10); p16(out + w + 2, 0xdc00 | (cp & 0x3ff)); }
            w += 4;
        } else {
            if (out) p16(out + w, cp);
            w += 2;
        }
    }
    return w;
}

/* str.lower(), str.upper() for the scripts that occur in tags. Full Unicode tables
   are not needed for sorting. */
static uint32_t lc(uint32_t c)
{
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    if (c >= 0x100 && c <= 0x17f) {
        if (c == 0x130) return 'i';
        if (c == 0x178) return 0xff;
        if (c == 0x138 || c == 0x149 || c == 0x17f) return c;
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) return (c & 1) ? c + 1 : c;
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3ab && c != 0x3a2) return c + 32;
    if (c == 0x386) return 0x3ac;
    if (c >= 0x388 && c <= 0x38a) return c + 37;
    if (c == 0x38c) return 0x3cc;
    if (c == 0x38e || c == 0x38f) return c + 63;
    if (c >= 0x400 && c <= 0x40f) return c + 80;
    if (c >= 0x410 && c <= 0x42f) return c + 32;
    if (c >= 0x1e00 && c <= 0x1eff && !(c >= 0x1e96 && c <= 0x1e9f)) return (c & 1) ? c : c + 1;
    if (c >= 0x2160 && c <= 0x216f) return c + 16;
    if (c >= 0xff21 && c <= 0xff3a) return c + 32;
    return c;
}
static uint32_t uc(uint32_t c)
{
    if (c < 0x80) return (c >= 'a' && c <= 'z') ? c - 32 : c;
    if (c == 0xb5) return 0x39c;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;
    if (c == 0xff) return 0x178;
    if (c >= 0x100 && c <= 0x17f) {
        if (c == 0x131) return 'I';
        if (c == 0x17f) return 'S';
        if (c == 0x138 || c == 0x149) return c;
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) return (c & 1) ? c : c - 1;
        return (c & 1) ? c - 1 : c;
    }
    if (c == 0x3c2) return 0x3a3;
    if (c >= 0x3b1 && c <= 0x3cb) return c - 32;
    if (c == 0x3ac) return 0x386;
    if (c >= 0x3ad && c <= 0x3af) return c - 37;
    if (c == 0x3cc) return 0x38c;
    if (c == 0x3cd || c == 0x3ce) return c - 63;
    if (c >= 0x430 && c <= 0x44f) return c - 32;
    if (c >= 0x450 && c <= 0x45f) return c - 80;
    if (c >= 0x1e00 && c <= 0x1eff && !(c >= 0x1e96 && c <= 0x1e9f)) return (c & 1) ? c - 1 : c;
    if (c >= 0x2170 && c <= 0x217f) return c - 16;
    if (c >= 0xff41 && c <= 0xff5a) return c - 32;
    return c;
}
static int is_digit(uint32_t c)
{
    return (c >= '0' && c <= '9') || c == 0xb2 || c == 0xb3 || c == 0xb9 ||
           (c >= 0x660 && c <= 0x669) || (c >= 0xff10 && c <= 0xff19);
}
static int is_alnum(uint32_t c)
{
    if (c < 0x80) return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
    if (c < 0x100) return c == 0xaa || c == 0xb2 || c == 0xb3 || c == 0xb5 || c == 0xb9 || c == 0xba ||
                          (c >= 0xbc && c <= 0xbe) || (c >= 0xc0 && c != 0xd7 && c != 0xf7);
    return (c >= 0x100 && c <= 0x2af) ||
           (c >= 0x370 && c <= 0x3ff && c != 0x375 && c != 0x37e && c != 0x384 && c != 0x385 && c != 0x387 && c != 0x3f6) ||
           (c >= 0x400 && c <= 0x52f && !(c >= 0x482 && c <= 0x489)) ||
           (c >= 0x5d0 && c <= 0x5ea) || (c >= 0x620 && c <= 0x64a) || (c >= 0x660 && c <= 0x669) ||
           (c >= 0x1e00 && c <= 0x1fbc) || (c >= 0x2160 && c <= 0x2188) ||
           (c >= 0x3041 && c <= 0x3096) || (c >= 0x30a1 && c <= 0x30fa) || (c >= 0x3400 && c <= 0x4dbf) ||
           (c >= 0x4e00 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0xff10 && c <= 0xff19) || (c >= 0xff21 && c <= 0xff3a) || (c >= 0xff41 && c <= 0xff5a) ||
           (c >= 0xff66 && c <= 0xff9d);
}

/* Composes base + combining mark (NFC), so a name stored decomposed matches its precomposed form. */
static uint32_t nfc_pair(uint32_t b, uint32_t m)
{
    int lo = 0, hi = (int)(sizeof nfc_tab / sizeof nfc_tab[0]) - 1;
    uint32_t key = b << 16 | m;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t k = (uint32_t)nfc_tab[mid][0] << 16 | nfc_tab[mid][1];
        if (k == key) return nfc_tab[mid][2];
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

/* ---------------- tags ---------------- */
enum { T_TITLE, T_ARTIST, T_ALBUM, T_ALBUMARTIST, T_GENRE, T_TRACKNUMBER,
       T_TRACKTOTAL, T_DISCNUMBER, T_DATE, T_COMPOSER, NTAGS };
static const char *const tag_names[NTAGS] = {
    "TITLE", "ARTIST", "ALBUM", "ALBUMARTIST", "GENRE", "TRACKNUMBER",
    "TRACKTOTAL", "DISCNUMBER", "DATE", "COMPOSER" };
struct tags { const uint8_t *v[NTAGS]; int n[NTAGS]; };
static uint8_t *tagbuf;     /* tagbuf_cap bytes: Vorbis comment / tag read scratch (allocated on tmem) */
static uint32_t tagbuf_cap;
static struct cover *covers;
static uint32_t picture_offset, picture_size;

/* A FLAC PICTURE block stores MIME and description lengths in big endian. */
static uint32_t picture_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void flac_picture(int fd, long offset, long bytes)
{
    uint8_t header[8];
    if (bytes < 32 || ls_read(fd, header, 8) != 8) return;
    if (picture_size && picture_word(header) != 3) return;
    uint32_t mime = picture_word(header + 4);
    if (mime > (uint32_t)bytes - 32) return;
    long pos = offset + 8 + mime;
    if (ls_seek(fd, pos) != pos || ls_read(fd, header, 4) != 4) return;
    uint32_t desc = picture_word(header);
    if (desc > (uint32_t)bytes - 32 - mime) return;
    pos += 20 + desc;
    if (ls_seek(fd, pos) != pos || ls_read(fd, header, 4) != 4) return;
    uint32_t length = picture_word(header);
    if (length && length <= (uint32_t)bytes - 32 - mime - desc) {
        picture_offset = pos + 4;
        picture_size = length;
    }
}

static int key_is(const uint8_t *k, int kn, const char *name)
{
    int i;
    for (i = 0; i < kn && name[i]; i++) {
        uint8_t c = k[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c != (uint8_t)name[i]) return 0;
    }
    return i == kn && !name[i];
}

/* Follow block lengths across large pictures without buffering their payload. */
static int open_media(const char *path)
{
    int fd = ls_open_r(path);
    if (fd < 0) LS_SNPRINTF(skip_reason, sizeof skip_reason, "open failed code=%d", fd);
    return fd;
}

static int read_flac(const char *path, uint32_t *sr, uint64_t *ns, struct tags *t)
{
    uint8_t h[4], si[18];
    long fsz, lim, p = 4;
    int got = 0, vc = 0, fd = open_media(path);
    LS_MEMSET(t, 0, sizeof *t);
    if (fd < 0)
        return -1;
    fsz = ls_fsize(fd);
    lim = fsz;
    if (ls_read(fd, h, 4) != 4) { ls_close(fd); return -1; }
    if (!LS_MEMCMP(h, "ID3", 3)) {
        uint8_t id3[6];
        if (ls_read(fd, id3, 6) != 6) { ls_close(fd); return -1; }
        uint32_t length = 0;
        for (int i = 2; i < 6; i++) length = (length << 7) | (id3[i] & 127);
        p = 10 + length + ((id3[1] & 16) ? 10 : 0);
        if (ls_seek(fd, p) != p || ls_read(fd, h, 4) != 4) { ls_close(fd); return -1; }
        p += 4;
    }
    if (LS_MEMCMP(h, "fLaC", 4)) { ls_close(fd); return -1; }
    for (unsigned block = 0; block < 4096 && p <= lim - 4; block++) {
        long l;
        if (ls_seek(fd, p) != p || ls_read(fd, h, 4) != 4) break;
        l = (long)h[1] << 16 | h[2] << 8 | h[3];
        if (l > lim - p - 4)
            break;
        if ((h[0] & 0x7f) == 0) {
            if (l >= 18 && ls_read(fd, si, 18) == 18) {
                uint64_t x = 0;
                int i;
                for (i = 10; i < 18; i++) x = x << 8 | si[i];
                *sr = (uint32_t)(x >> 44);
                *ns = x & ((1ULL << 36) - 1);
                got = 1;
            }
        } else if ((h[0] & 0x7f) == 6) {
            flac_picture(fd, p + 4, l);
        } else if ((h[0] & 0x7f) == 4 && !vc && l >= 8 && l <= (long)tagbuf_cap) {
            /* Only the first comment block is read. */
            vc = 1;
            if (ls_read(fd, tagbuf, l) == l) {
                uint64_t q = 4 + (uint64_t)g32(tagbuf), cnt, i;
                if (q + 4 <= (uint64_t)l) {
                    cnt = g32(tagbuf + q);
                    q += 4;
                    for (i = 0; i < cnt && q + 4 <= (uint64_t)l; i++) {
                        uint64_t m = g32(tagbuf + q), e = q + 4 + m;
                        const uint8_t *s = tagbuf + q + 4;
                        int sn, kn, j;
                        if (e > (uint64_t)l) e = (uint64_t)l;
                        sn = (int)(e - (q + 4));
                        for (kn = 0; kn < sn && s[kn] != '='; kn++);
                        for (j = 0; j < NTAGS; j++)
                            if (!t->v[j] && key_is(s, kn, tag_names[j])) {
                                t->v[j] = s + (kn < sn ? kn + 1 : sn);
                                t->n[j] = kn < sn ? sn - kn - 1 : 0;
                            }
                        q += 4 + m;
                    }
                }
            }
        }
        p += 4 + l;
        if (h[0] & 0x80) break;
    }
    ls_close(fd);
    return got && *sr ? 0 : -1;
}

/* As flacsync.py num(): digits of the part-th '/'-separated field, blanks trimmed. */
static uint32_t tag_num(const uint8_t *s, int n, int part)
{
    int a = 0, b, i;
    uint32_t v = 0;
    while (part--) {                         /* skip one '/' */
        while (a < n && s[a] != '/') a++;
        if (a >= n) return 0;
        a++;
    }
    for (b = a; b < n && s[b] != '/'; b++);
    while (a < b && (s[a] == ' ' || (s[a] >= 9 && s[a] <= 13))) a++;
    if (a + 1 < b && s[a] == 0xc2 && s[a + 1] == 0xa0) a += 2;
    while (b > a && (s[b - 1] == ' ' || (s[b - 1] >= 9 && s[b - 1] <= 13))) b--;
    if (b - 1 > a && s[b - 2] == 0xc2 && s[b - 1] == 0xa0) b -= 2;
    if (a == b) return 0;
    for (i = a; i < b; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}
/* Byte length of the first `chars` UTF-8 characters (DATE[:4]). */
static int first_chars(const uint8_t *s, int n, int chars)
{
    int i = 0;
    while (i < n && chars--) { uint32_t cp; i += utf8_next(s + i, n - i, &cp); }
    return i;
}

/* ---------------- the database ---------------- */
struct sec {
    uint32_t type, offset, hl, body, bl, list, count;
};
struct imported {
    uint64_t samples;
    uint32_t type, bytes, mtime, art, art_size, stamp;
    uint16_t flags;
    uint8_t rebuild, art_changed;
    const char *path;
};
struct trk {
    uint8_t *h; /* writable header for imported tracks */
    const uint8_t *m;
    const uint8_t *counts;
    struct imported *info;
    uint32_t hl, ml, offset;
    uint32_t id, album;
    uint8_t dbid[8];
    uint8_t used, ours, deferred;
};

_Static_assert(sizeof(struct trk) <= 64, "ls_qsort element size");

struct key { const uint8_t *s[6]; uint32_t n[6]; uint32_t cd, tn; };
struct alb {
    const uint8_t *p;
    uint32_t offset, len, id;
    const uint8_t *k[2];
    uint32_t kn[2];
    int next;               /* next album in its bucket, -1 at the end */
};
struct fent { const char *path; uint32_t size, mtime; int old; int renamed; int video; int ord; struct cover *cover; struct trk *row; };   /* ord: 1-based place among its folder's files */
typedef struct ls_dirent de_t;
struct fchunk { struct fchunk *next; int n; struct fent e[FCHUNK]; };

static const struct ls_opts *OP;
static int stopped(void) { return OP->stop && OP->stop(); }
static int stop_sync(void)
{
    R->error = LS_STOPPED;
    return fail("Stopped, a computer needs the disk");
}
static struct reader source, rows;
/* Offsets below 128 MiB belong to iTunesDB. The high bit selects staged rows. */
#define STAGED_ROW 0x80000000u
static char row_path[PATHMAX];
static int stage_rows;
static uint32_t buffered;
static struct sha1 row_hash;
static uint8_t DB[0x6c];
static struct sec S[16]; static int NS;
static struct trk *OT; static int NOT;          /* tracks as read */
static struct trk *T; static int NT;            /* tracks as written */
static struct alb *AL; static int NAL, CAPAL;
#define ALBUM_BUCKETS 1024u                     /* a power of two */
static int *ALB; static uint32_t album_top;     /* first album of each bucket; highest album id */
static struct fent *F; static int NF;
static struct fchunk *FC0, *FCL;                /* files as the scan finds them, compacted into F */
static de_t *DE; static int DET;
static int ALS;                                 /* section holding the album list, -1 if none */
static uint32_t tmpl_hl;
static uint32_t next_item, item_base;           /* playlist item ids: above every existing one */
static char g_rel[PATHMAX], g_path[PATHMAX];

static int mhod_find(const uint8_t *m, uint32_t ml, uint32_t type, const uint8_t **s, uint32_t *n)
{
    uint32_t o = 0;
    while (o + 40 <= ml) {
        uint32_t l = g32(m + o + 8);
        if (l < 24 || l > ml - o) break;
        if (g32(m + o + 12) == type) {
            uint32_t sl = g32(m + o + 28);
            if (l < 40 || sl > l - 40 || (sl & 1)) break;
            *s = m + o + 40; *n = sl;
            return 1;
        }
        o += l;
    }
    *s = 0; *n = 0;
    return 0;
}
static int root_matches(const uint8_t *s, uint32_t n, const char *root)
{
    for (uint32_t i = 0; root[i]; i++) {
        if (2 * i + 2 > n) return 0;
        uint32_t c = g16(s + 2 * i);
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != (uint8_t)root[i]) return 0;
    }
    return 1;
}

static int is_ours(const uint8_t *h, const uint8_t *m, uint32_t ml)
{
    const uint8_t *s;
    uint32_t n;
    return g32(h + 4) >= LS_MARK + 16 && !LS_MEMCMP(h + LS_MARK, "RFS1", 4) &&
           mhod_find(m, ml, 2, &s, &n) &&
           (root_matches(s, n, ":music:") || root_matches(s, n, ":tv shows:"));
}

static const uint8_t *db_at(uint32_t pos, uint32_t n)
{
    struct reader *r = pos & STAGED_ROW ? &rows : &source;
    const uint8_t *p = window_at(r, pos & ~STAGED_ROW, n);
    if (!p)
        fail(r == &rows ? "cannot read temporary tracks" : "cannot read iTunesDB");
    return p;
}

static int db_copy(uint32_t pos, void *dest, uint32_t n)
{
    struct reader *r = pos & STAGED_ROW ? &rows : &source;
    if (!read_range(r, pos & ~STAGED_ROW, dest, n))
        return fail(r == &rows ? "cannot read temporary tracks" : "cannot read iTunesDB");
    return 0;
}

/* Keep only fields needed by the current pass. Unknown metadata stays on disk. */
static int disk_strings(uint32_t pos, uint32_t bytes, const uint32_t *types, int count,
                        const uint8_t **strings, uint32_t *lengths, int temp,
                        const struct key *previous)
{
    LS_MEMSET(strings, 0, count * sizeof *strings);
    LS_MEMSET(lengths, 0, count * sizeof *lengths);
    while (bytes >= 40) {
        const uint8_t *h = db_at(pos, 40);
        if (!h)
            return -1;
        uint32_t len = g32(h + 8), type = g32(h + 12), n = g32(h + 28);
        if (len < 24 || len > bytes)
            break;
        for (int i = 0; i < count; i++) {
            if (types[i] != type || strings[i] || len < 40 || n > len - 40 || (n & 1))
                continue;
            /* Adjacent tracks often share the album, artist, genre and composer. */
            if (previous && n && previous->n[i] == n && n <= WINDOW - READ_BLOCK) {
                const uint8_t *data = db_at(pos + 40, n);
                if (!data) return -1;
                if (!LS_MEMCMP(data, previous->s[i], n)) {
                    strings[i] = previous->s[i];
                    lengths[i] = n;
                    break;
                }
            }
            uint8_t *value = temp ? tmem(n + 2) : amem(n + 2);
            if (!value)
                return no_memory();
            if (db_copy(pos + 40, value, n) < 0)
                return -1;
            strings[i] = value;
            lengths[i] = n;
            if (count == 1)
                return 0;
        }
        pos += len;
        bytes -= len;
    }
    return 0;
}

static int location(const struct trk *t, const uint8_t **s, uint32_t *n)
{
    if (t->h)
        return mhod_find(t->m, t->ml, 2, s, n);
    const uint32_t type = 2;
    if (disk_strings(t->offset + t->hl, t->ml, &type, 1, s, n, 1, NULL) < 0)
        return -1;
    return *s != NULL;
}

static int needs_rebuild(const struct trk *t);

static int describe_row(struct trk *t)
{
    const uint8_t *h = t->h;
    NEW(t->info, sizeof *t->info);
    *t->info = (struct imported){
        .samples = g64(h + 0xbc), .type = g32(h + 24), .bytes = g32(h + 36),
        .mtime = g32(h + 32), .art = g32(h + 0x160), .art_size = g32(h + 0x80),
        .stamp = g32(h + LS_MARK + 12), .flags = g16(h + LS_MARK + 6),
        .rebuild = needs_rebuild(t)
    };
    t->ours = 1;
    return 0;
}

/* Materialize at most one old row in temporary space for comparison or editing. */
static int load_row(struct trk *t)
{
    TNEW(t->h, t->hl + t->ml);
    if (db_copy(t->offset, t->h, t->hl + t->ml) < 0) return -1;
    t->m = t->h + t->hl;
    return 0;
}

static int flush_rows(void)
{
    for (uint32_t off = 0; off < buffered;) {
        long n = ls_write(rows.fd, rows.data + off, buffered - off);
        if (n <= 0) return fail("cannot write temporary tracks");
        off += n;
    }
    buffered = 0;
    return 0;
}

static int save_row(struct trk *t, uint8_t *h)
{
    uint32_t len = g32(h + 8);
    *t = (struct trk){.id = g32(h + 16), .album = g32(h + 0x120),
                      .hl = g32(h + 4), .h = h};
    t->ml = len - t->hl;
    t->m = h + t->hl;
    LS_MEMCPY(t->dbid, h + 0x70, 8);
    if (describe_row(t) < 0) return -1;
    if (stage_rows) {
        if (len > MAX_DB_SIZE - rows.size) return fail("new iTunesDB too large");
        if (rows.fd < 0) {
            uint8_t *buf;
            NEW(buf, WINDOW + ALIGNMENT - 1);
            rows.data = aligned_buffer(buf);
            rows.fd = ls_open_w(row_path);
            if (rows.fd < 0) return fail("cannot stage temporary tracks");
            sha1_init(&row_hash);
        }
        t->offset = STAGED_ROW | rows.size;
        t->h = NULL;
        t->m = NULL;
        rows.size += len;
        sha1_upd(&row_hash, h, len);
        while (len) {
            uint32_t part = WINDOW - buffered;
            if (part > len) part = len;
            LS_MEMCPY(rows.data + buffered, h, part);
            buffered += part;
            h += part;
            len -= part;
            if (buffered == WINDOW && flush_rows() < 0) return -1;
        }
    }
    NT++;
    return 1;
}

static int reopen_rows(void)
{
    if (rows.fd < 0) return 0;
    if (flush_rows() < 0) return -1;
    uint8_t expected[20], actual[20];
    sha1_fin(&row_hash, expected);
    for (unsigned chunk = WINDOW; ; chunk = RETRY_BYTES) {
        int rc = ls_close(rows.fd);
        rows.fd = -1;
        if (rc || flush_for_readback()) return fail("cannot flush temporary tracks");
        rows.fd = ls_open_r(row_path);
        if (rows.fd < 0 || ls_fsize(rows.fd) != (long)rows.size)
            return fail("cannot reopen temporary tracks");
        sha1_init(&row_hash);
        for (uint32_t pos = 0; pos < rows.size; pos += chunk) {
            uint32_t n = rows.size - pos;
            if (n > chunk) n = chunk;
            if (ls_read(rows.fd, rows.data, n) != (long)n)
                return fail("cannot read temporary tracks");
            sha1_upd(&row_hash, rows.data, n);
        }
        sha1_fin(&row_hash, actual);
        if (!LS_MEMCMP(expected, actual, 20)) return 0;
        if (chunk == RETRY_BYTES) return fail("temporary track verification failed");
        ls_diagnostic("retry temporary track verification");
    }
}

static int parse_db(void)
{
    if (db_copy(0, DB, sizeof DB) < 0)
        return -1;
    uint32_t o = g32(DB + 4);
    NS = NOT = 0;
    ALS = -1;
    int tracks = -1;
    if (LS_MEMCMP(DB, "mhbd", 4) || o < sizeof DB || o > source.size ||
        g32(DB + 8) != source.size)
        return fail("iTunesDB header not understood");

    while (o < source.size) {
        const uint8_t *h = db_at(o, 16);
        if (!h || LS_MEMCMP(h, "mhsd", 4) || NS == 16)
            return fail("iTunesDB section not understood");
        uint32_t hl = g32(h + 4), tl = g32(h + 8), type = g32(h + 12);
        if (hl < 16 || tl < hl || tl > source.size - o)
            return fail("iTunesDB section size bad");
        struct sec *sec = &S[NS];
        *sec = (struct sec){type, o, hl, o + hl, tl - hl, 0, 0};
        o += tl;
        int idx = NS++;
        if (type < 1 || type > 4)
            continue;

        const uint8_t *b = db_at(sec->body, 12);
        if (!b || sec->bl < 12)
            return fail("iTunesDB list bad");
        sec->list = g32(b + 4);
        sec->count = g32(b + 8);
        if (sec->list < 12 || sec->list > sec->bl ||
            sec->count > (sec->bl - sec->list) / 32)
            return fail("invalid list count");
        if (type == 1) {
            if (LS_MEMCMP(b, "mhlt", 4) || tracks >= 0)
                return fail("iTunesDB track list bad");
            tracks = idx;
        } else if (type == 4) {
            if (LS_MEMCMP(b, "mhla", 4) || ALS >= 0)
                return fail("iTunesDB album list bad");
            ALS = idx;
        } else {
            if (LS_MEMCMP(b, "mhlp", 4))
                return fail("invalid playlist list");
            uint32_t pos = sec->body + sec->list;
            for (uint32_t j = 0; j < sec->count; j++) {
                const uint8_t *pl = db_at(pos, 40);
                if (!pl || LS_MEMCMP(pl, "mhyp", 4))
                    return fail("invalid playlist");
                uint32_t head = g32(pl + 4), size = g32(pl + 8);
                if (head < 40 || size < head || size > o - pos ||
                    g32(pl + 16) > (size - head) / 28)
                    return fail("invalid playlist size");
                pos += size;
            }
        }
    }
    if (tracks < 0)
        return fail("missing track list");
    struct sec *sec = &S[tracks];
    NOT = sec->count;
    tmpl_hl = MHIT_DEFLEN;
    uint32_t pos = sec->body + sec->list;
    if ((uint32_t)NOT > (sec->bl - sec->list) / 0x170)
        return fail("invalid track count");
    NEW(OT, (NOT + 1) * sizeof *OT);
    LS_MEMSET(OT, 0, (NOT + 1) * sizeof *OT);
    for (int k = 0; k < NOT; k++) {
        const uint8_t *h = db_at(pos, 0x170);
        if (!h || LS_MEMCMP(h, "mhit", 4))
            return fail("iTunesDB track bad");
        uint32_t hl = g32(h + 4), tl = g32(h + 8);
        if (hl < 0x170 || tl < hl || tl > sec->body + sec->bl - pos)
            return fail("iTunesDB track size bad");
        if (!k)
            tmpl_hl = hl;
        struct trk *t = &OT[k];
        t->offset = pos;
        t->hl = hl;
        t->ml = tl - hl;
        t->id = g32(h + 16);
        t->album = g32(h + 0x120);
        LS_MEMCPY(t->dbid, h + 0x70, 8);
        if (hl >= LS_MARK + 16) {
            const uint8_t *mark = db_at(pos + LS_MARK, 4);
            if (!mark)
                return -1;
            if (!LS_MEMCMP(mark, "RFS1", 4)) {
                size_t saved = t_used;
                if (load_row(t) < 0) return -1;
                if (is_ours(t->h, t->m, t->ml) && describe_row(t) < 0) return -1;
                t->h = NULL;
                t->m = NULL;
                t_used = saved;
            }
        }
        pos += tl;
    }
    return 0;
}

/* Bucket of an album by its title and artist, both UTF-16 (FNV-1a). */
static uint32_t album_bucket(const uint8_t *title, uint32_t tn, const uint8_t *artist, uint32_t an)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < tn; i++) h = (h ^ title[i]) * 16777619u;
    h = (h ^ 0xff) * 16777619u;
    for (uint32_t i = 0; i < an; i++) h = (h ^ artist[i]) * 16777619u;
    return (h ^ h >> 16) & (ALBUM_BUCKETS - 1);
}

static void album_link(int i)
{
    struct alb *a = &AL[i];
    int *first = &ALB[album_bucket(a->k[0], a->kn[0], a->k[1], a->kn[1])];
    a->next = *first;
    *first = i;
    if (a->id > album_top) album_top = a->id;
}

static int load_albums(void)
{
    NAL = 0;
    CAPAL = NF + 1;
    if (ALS >= 0)
        CAPAL += S[ALS].count;
    NEW(AL, CAPAL * sizeof *AL);
    NEW(ALB, ALBUM_BUCKETS * sizeof *ALB);
    for (uint32_t i = 0; i < ALBUM_BUCKETS; i++) ALB[i] = -1;
    album_top = 0;
    if (ALS < 0)
        return 0;

    const struct sec *sec = &S[ALS];
    uint32_t pos = sec->body + sec->list;
    const uint32_t types[] = {200, 201};
    for (uint32_t k = 0; k < sec->count; k++) {
        const uint8_t *h = db_at(pos, 32);
        if (!h || LS_MEMCMP(h, "mhia", 4))
            return fail("iTunesDB album bad");
        uint32_t hl = g32(h + 4), tl = g32(h + 8);
        if (hl < 32 || tl < hl || tl > sec->body + sec->bl - pos)
            return fail("iTunesDB album size bad");
        struct alb *a = &AL[NAL++];
        *a = (struct alb){.offset = pos, .len = tl, .id = g32(h + 16)};
        if (disk_strings(pos + hl, tl - hl, types, 2, a->k, a->kn, 0, NULL) < 0)
            return -1;
        pos += tl;
    }
    /* From the end, so that the first of two equal albums is found first. */
    for (int i = NAL; i--;) album_link(i);
    return 0;
}

/* ---------------- scanning /Music and /TV Shows ---------------- */
static int g_video;             /* scanning /TV Shows: .m4v and .mp4 files, else music */
static int de_cmp(const void *a, const void *b)
{
    const uint8_t *x = (const uint8_t *)((const de_t *)a)->name;
    const uint8_t *y = (const uint8_t *)((const de_t *)b)->name;
    while (*x && *x == *y) { x++; y++; }
    return (int)*x - (int)*y;
}
static int has_ext(const char *n, const char *ext)
{
    size_t l = LS_STRLEN(n), e = LS_STRLEN(ext);
    if (l <= e || (n[0] == '.' && n[1] == '_')) return 0;
    for (size_t i = 0; i < e; i++) {
        char c = n[l - e + i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != ext[i]) return 0;
    }
    return 1;
}

#include "audio_tags.h"

static int is_media_name(const char *n)
{
    return g_video ? has_ext(n, ".m4v") || has_ext(n, ".mp4") : at_is_audio_ext(n);
}
static int fadd(const char *p, uint32_t size, uint32_t mtime, int ord)
{
    struct fchunk *c = FCL;
    struct fent *e;
    if (!c || c->n == FCHUNK) {
        NEW(c, sizeof *c);
        c->next = 0; c->n = 0;
        if (FCL) FCL->next = c; else FC0 = c;
        FCL = c;
    }
    e = &c->e[c->n++];
    e->path = p; e->size = size; e->mtime = mtime; e->old = -1; e->renamed = 0; e->video = g_video; e->ord = ord;
    NF++;
    return 0;
}
static int compact_files(void)
{
    int k = 0;
    NEW(F, (NF + 1) * sizeof *F);
    for (struct fchunk *c = FC0; c; c = c->next) { LS_MEMCPY(F + k, c->e, c->n * sizeof *F); k += c->n; }
    return 0;
}
static int playlists_only, partial_music, partial_lists;
static int unread_music;   /* a folder of songs was not read to its end */
struct unreadable {
    struct unreadable *next;
    int units;
    uint16_t key[];
};
static struct unreadable *unreadable;
static int path_key(const char *path, uint16_t *key);

static int defer_directory(const char *path, int unread)
{
    if (playlists_only) partial_lists = 1;
    else {
        struct unreadable *dir;
        NEW(dir, sizeof *dir + 2 * LS_STRLEN(path));
        dir->units = path_key(path, dir->key);
        dir->next = unreadable;
        unreadable = dir;
        if (!g_video) partial_music = 1;
        if (unread) unread_music = 1;
    }
    R->skipped++;
    ls_diagnostic("defer folder, preserving previous entries | %s", path);
    return 0;
}

static int is_m3u(const char *n);
static int add_playlist(const de_t *e, int ext);
static int folder_playlist(const char **members, int count);

/* Scan order as os.walk: a folder's files (sorted), then its subfolders (sorted). */
static int scan(int rl, int depth)
{
    struct ls_dirent e;
    int start = DET, i, first = 0;
    struct cover *cover = NULL;
    size_t tsave = t_used;
    void *d;
    if (stopped()) return stop_sync();
    LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, g_rel);
    d = ls_opendir(g_path);
    if (!d) {
        dir_failure(g_rel);
        if (depth) return defer_directory(g_rel, 1);
        size_t l = LS_STRLEN(g_rel);
        LS_SNPRINTF(R->msg, sizeof R->msg, "can't open %s%.70s", l > 70 ? "..." : "", g_rel + (l > 70 ? l - 70 : 0));
        return -1;
    }
    int entry;
    while ((entry = ls_readdir(d, &e)) > 0) {
        size_t n = LS_STRLEN(e.name);
        char *nm;
        if (e.name[0] == '.') continue;
        if (DET == MAXDE) {
            ls_closedir(d);
            ls_diagnostic("scan limit %d | %s", MAXDE, g_rel);
            return fail("too many entries in one folder");
        }
        if (!(nm = tmem(n + 1))) { ls_closedir(d); return no_memory(); }
        LS_MEMCPY(nm, e.name, n + 1);
        DE[DET].name = nm; DE[DET].size = e.size; DE[DET].mtime = e.mtime; DE[DET].is_dir = e.is_dir ? 1 : 0;
        DET++;
    }
    ls_closedir(d);
    if (entry < 0) {
        dir_failure(g_rel);
        DET = start;
        t_used = tsave;
        return depth ? defer_directory(g_rel, 1) : fail("directory read failed");
    }
    ls_qsort(DE + start, DET - start, sizeof *DE, de_cmp);
    const char **members = NULL;
    static const char prefix[] = "/MUSIC/PLAYLISTS/";
    if (!g_video && !playlists_only && rl >= (int)sizeof prefix &&
        key_is((const uint8_t *)g_rel, sizeof prefix - 1, prefix)) {
        int count = 0;
        for (i = start; i < DET; i++) {
            if (DE[i].is_dir) continue;
            if (is_m3u(DE[i].name)) { count = 0; break; }
            if (is_media_name(DE[i].name)) count++;
        }
        if (count) NEW(members, count * sizeof *members);
    }
    for (i = start; i < DET; i++) {
        size_t n = LS_STRLEN(DE[i].name);
        char *p;
        if (DE[i].is_dir) continue;
        int ext = g_video ? 0 : is_m3u(DE[i].name);
        if (ext) {
            if (rl + 1 + n > 255) {
                ls_diagnostic("playlist path exceeds 255 bytes | %s/%s", g_rel, DE[i].name);
                if (playlists_only) partial_lists = 1;
                else partial_music = 1;
                R->deferred_playlists++;
                continue;
            }
            if (add_playlist(&DE[i], ext) < 0) return -1;
            continue;
        }
        if (playlists_only) continue;
        if (!is_media_name(DE[i].name)) {
            const char *name = DE[i].name;
            if (!has_ext(name, ".jpg") && !has_ext(name, ".jpeg") && !has_ext(name, ".png"))
                ls_diagnostic("ignored file type | %s/%s", g_rel, name);
            continue;
        }
        if (NF == MAXFILES) {
            ls_diagnostic("file limit %d | %s/%s", MAXFILES, g_rel, DE[i].name);
            return fail("too many files");
        }
        if (rl + 1 + n > 255) {
            ls_diagnostic("skip path exceeds 255 bytes | %s/%s", g_rel, DE[i].name);
            R->skipped++;
            continue;
        }
        NEW(p, rl + n + 2);
        LS_MEMCPY(p, g_rel, rl);
        p[rl] = '/';
        LS_MEMCPY(p + rl + 1, DE[i].name, n + 1);
        /* an 8.3 name lists as its upper-case short name (S01E01.M4V), and the video player never
           opens a location ending .M4V; the file system ignores case, so the extension goes lower */
#ifndef LS_KEEP_EXT_CASE                 /* emulator test of the OS patch alone (videotest.py) */
        if (g_video) for (char *x = p + rl + 1 + n - 4; *x; x++) if (*x >= 'A' && *x <= 'Z') *x += 32;
#endif
        if (!g_video && !cover) {
            NEW(cover, sizeof *cover);
            *cover = (struct cover){.next = covers};
            covers = cover;
            for (int j = start; j < DET; j++) {
                const char *name = DE[j].name;
                if (DE[j].is_dir || !DE[j].size) continue;
                if (!key_is((const uint8_t *)name, LS_STRLEN(name), "COVER.JPG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "COVER.JPEG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "FOLDER.JPG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "FRONT.JPG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "ALBUMART.JPG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "COVER.PNG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "FOLDER.PNG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "FRONT.PNG") &&
                    !key_is((const uint8_t *)name, LS_STRLEN(name), "ALBUMART.PNG"))
                    continue;
                char *path;
                size_t len = rl + 2 + LS_STRLEN(name);
                NEW(path, len);
                LS_SNPRINTF(path, len, "%s/%s", g_rel, name);
                cover->path = path;
                cover->size = DE[j].size;
                cover->stamp = (DE[j].size ^ DE[j].mtime) | 1;
                break;
            }
        }
        if (fadd(p, DE[i].size, DE[i].mtime, first + 1) < 0) return -1;
        FCL->e[FCL->n - 1].cover = cover;
        FCL->e[FCL->n - 1].row = NULL;
        if (members) members[first] = p;
        first++;
    }
    if (members && first && folder_playlist(members, first) < 0) return -1;
    for (i = start; i < DET; i++) {
        size_t n = LS_STRLEN(DE[i].name);
        if (!DE[i].is_dir) continue;
        if (n >= sizeof g_rel - rl - 1) return fail("directory path too long");
        g_rel[rl] = '/';
        LS_MEMCPY(g_rel + rl + 1, DE[i].name, n + 1);
        if (depth >= MAXDEPTH || rl + 1 + n > 255) {
            if (depth >= MAXDEPTH) ls_diagnostic("depth limit %d | %s", MAXDEPTH, g_rel);
            else ls_diagnostic("skip path exceeds 255 bytes | %s", g_rel);
            if (defer_directory(g_rel, 0) < 0) return -1;
        } else if (scan(rl + 1 + (int)n, depth + 1) < 0) return -1;
        g_rel[rl] = 0;
    }
    DET = start;
    t_used = tsave;
    return 0;
}

/* ---------------- matching files to entries ---------------- */
/* File location as UTF-16 units, NFC-composed, for comparison. */
static int loc_key(const uint8_t *u16, uint32_t n, uint16_t *out)
{
    int k = 0;
    for (uint32_t i = 0; i + 1 < n; i += 2) {
        uint32_t c = g16(u16 + i), m;
        if (k && c >= 0x300 && c <= 0x36f && (m = nfc_pair(out[k - 1], c))) { out[k - 1] = (uint16_t)m; continue; }
        out[k++] = (uint16_t)c;
    }
    return k;
}
static int u16ieq(const uint16_t *a, const uint16_t *b, int n)
{
    for (int i = 0; i < n; i++) if (lc(a[i]) != lc(b[i])) return 0;
    return 1;
}
static uint32_t key_hash(const uint16_t *k, int n, int fold)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= fold ? lc(k[i]) : k[i]; h *= 16777619u; }
    return h;
}
/* Index the paths already retained by the scan. Verify every hash match using
 * the complete normalized path, including collisions and duplicate names. */
static int path_key(const char *path, uint16_t *key)
{
    uint8_t *raw = (uint8_t *)key;
    return loc_key(raw, u8to16((const uint8_t *)path, LS_STRLEN(path), raw, 1), key);
}

static int track_key(const struct trk *t, uint16_t *key)
{
    if (t->info && t->info->path) return path_key(t->info->path, key);
    const uint8_t *s;
    uint32_t n;
    size_t saved = t_used;
    int found = location(t, &s, &n);
    int len = found > 0 && n <= 4 * PATHMAX ? loc_key(s, n, key) : 0;
    t_used = saved;
    return found < 0 ? -1 : len;
}

struct path_index {
    int *table;
    uint32_t mask;
    uint16_t *key, *other;
    const struct trk *tracks;
};

static int index_paths(struct path_index *idx, const struct trk *tracks, int count)
{
    uint32_t cap = 64;
    while (cap < 2 * (uint32_t)count + 2) cap <<= 1;
    idx->mask = cap - 1;
    idx->tracks = tracks;
    TNEW(idx->table, cap * sizeof *idx->table);
    TNEW(idx->key, 4 * PATHMAX);
    TNEW(idx->other, 4 * PATHMAX);
    for (uint32_t j = 0; j < cap; j++) idx->table[j] = -1;
    for (int i = 0; i < count; i++) {
        int n = tracks ? track_key(&tracks[i], idx->key) : path_key(F[i].path, idx->key);
        if (n < 0) return -1;
        if (!n) continue;
        uint32_t h = key_hash(idx->key, n, idx->tracks != NULL) & idx->mask;
        while (idx->table[h] >= 0) h = (h + 1) & idx->mask;
        idx->table[h] = i;
    }
    return 0;
}

static int lookup_path(struct path_index *idx, int n, int *found)
{
    int folded = -1;
    for (uint32_t h = key_hash(idx->key, n, idx->tracks != NULL) & idx->mask; idx->table[h] >= 0;
         h = (h + 1) & idx->mask) {
        int i = idx->table[h];
        if (!idx->tracks && F[i].old != -1) continue;
        int len = idx->tracks ? track_key(&idx->tracks[i], idx->other) : path_key(F[i].path, idx->other);
        if (len < 0) return -1;
        if (len == n && !LS_MEMCMP(idx->key, idx->other, n * 2)) {
            *found = i;
            return 0;
        }
        if (idx->tracks && len == n && u16ieq(idx->key, idx->other, n))
            folded = folded == -1 ? i : -2;
    }
    *found = folded >= 0 ? folded : -1;
    return 0;
}

static void report_unmatched(const uint16_t *key, int n)
{
    if (!root_matches((const uint8_t *)key, 2 * n, ":music:")) return;
    if (++R->unmatched_desktop > 20) return;
    size_t pos = 0;
    for (int j = 0; j < n && pos + 4 < sizeof g_path; j++) {
        uint32_t cp = key[j];
        if (cp >= 0xd800 && cp <= 0xdbff && j + 1 < n &&
            key[j + 1] >= 0xdc00 && key[j + 1] <= 0xdfff)
            cp = 0x10000 + ((cp - 0xd800) << 10) + key[++j] - 0xdc00;
        pos += utf8_encode((uint8_t *)g_path + pos, cp == ':' ? '/' : cp);
    }
    g_path[pos] = 0;
    ls_diagnostic("preserved unmarked track absent from scan | %s", g_path);
}

static int match_files(void)
{
    if (!NF || !NOT) return 0;
    size_t saved = t_used;
    struct path_index idx;
    if (index_paths(&idx, NULL, NF) < 0) return -1;
    for (int i = 0; i < NOT; i++) {
        int f, n = track_key(&OT[i], idx.key);
        if (n < 0 || lookup_path(&idx, n, &f) < 0) return -1;
        if (f < 0) {
            if (!OT[i].ours) report_unmatched(idx.key, n);
            continue;
        }
        F[f].old = OT[i].ours ? i : -2;
        OT[i].used = 1;
    }
    t_used = saved;
    return 0;
}

/* Title tag, or else the file name without extension (as os.path.splitext: last dot, unless
   only dots precede it). */
static void pick_title(const struct fent *f, const struct tags *tg, const uint8_t **title, int *titlen, int *fromname)
{
    *title = tg->v[T_TITLE]; *titlen = tg->n[T_TITLE]; *fromname = 0;
    if (!*title || !*titlen) {
        int l = (int)LS_STRLEN(f->path), base, dot, k;
        for (base = l; base > 0 && f->path[base - 1] != '/'; base--);
        for (dot = l - 1; dot > base && f->path[dot] != '.'; dot--);
        if (dot <= base || f->path[dot] != '.') dot = l;
        else {
            for (k = base; k < dot && f->path[k] == '.'; k++);
            if (k == dot) dot = l;
        }
        *title = (const uint8_t *)f->path + base; *titlen = dot - base; *fromname = 1;
        if (fat_names && l - base <= 12) {
            static uint8_t name[36];
            int pos = 0;
            for (int i = 0; i < *titlen;) {
                uint32_t cp;
                i += filename_next(*title + i, *titlen - i, &cp);
                pos += utf8_encode(name + pos, cp);
            }
            *title = name;
            *titlen = pos;
        }
    }
}

/* Finder writes the location mhod (type 2) last; entries are kept in that form. */
static int last_is_loc(const struct trk *t)
{
    uint32_t mo = 0, last = 0, k;
    for (k = 0; k < g32(t->h + 12) && mo + 16 <= t->ml; k++) {
        uint32_t l = g32(t->m + mo + 8);
        if (l < 16) break;
        last = g32(t->m + mo + 12);
        mo += l;
    }
    return last == 2;
}
static int has_marker(const struct trk *t)
{
    return t->hl >= LS_MARK + 16 && !LS_MEMCMP(t->h + LS_MARK, "RFS1", 4) && g16(t->h + LS_MARK + 4) == LS_VER;
}
/* Entries the OS would not resolve, or that come from an older sync, are rebuilt once. */
static int needs_rebuild(const struct trk *t)
{
    if (!last_is_loc(t)) return 1;
    if (!has_marker(t)) return 1;
    /* an episode with remember-position (0xa6): the OS bootlooped on it after a play */
    if (t->hl > 0xa6 && g32(t->h + 24) == M4V_TYPE && t->h[0xa6]) return 1;
    return 0;
}
/* ---------------- renames ---------------- */
/* Keep inaccessible subtrees out of both move detection and deletion. */
static int retain_unreadable(void)
{
    if (!unreadable) return 0;
    size_t saved = t_used;
    uint16_t *key;
    TNEW(key, 4 * PATHMAX);
    for (int i = 0; i < NOT; i++) {
        if (!OT[i].ours || OT[i].used) continue;
        int n = track_key(&OT[i], key);
        if (n <= 0) return fail("cannot verify existing path");
        for (struct unreadable *d = unreadable; d; d = d->next) {
            if (n <= d->units || key[d->units] != ':' || !u16ieq(key, d->key, d->units)) continue;
            OT[i].used = OT[i].deferred = 1;
            R->kept++;
            break;
        }
    }
    t_used = saved;
    return 0;
}

/* tag (UTF-8) against a string record (UTF-16): equal if both absent or the same text */
static int tag_eq(const struct trk *t, uint32_t type, const uint8_t *v, int n, uint8_t *u16)
{
    const uint8_t *s; uint32_t sn, w;
    int have = mhod_find(t->m, t->ml, type, &s, &sn);
    if (!v || !n) return !have || !sn;
    if (!have) return 0;
    w = u8to16(v, n, NULL, 0);
    if (w > 4 * PATHMAX - 2 || w != sn) return 0;
    u8to16(v, n, u16, 0);
    return !LS_MEMCMP(u16, s, sn);
}
/* Forgets the files marked with an entry of -2. */
static void drop_files(void)
{
    int count = 0;
    for (int f = 0; f < NF; f++)
        if (F[f].old != -2) F[count++] = F[f];
    NF = count;
}

/* The entry of a missing track stays as it is for this sync. */
static void keep_missing(struct trk *t)
{
    t->used = t->deferred = 1;
    R->kept++;
}

static int reads_fully(const char *path, uint32_t size)
{
    int fd = ls_open_r(path);
    if (fd < 0) return 0;
    while (size && !stopped()) {
        long n = ls_read(fd, tagbuf, size < tagbuf_cap ? (long)size : (long)tagbuf_cap);
        if (n <= 0) break;
        size -= (uint32_t)n;
    }
    ls_close(fd);
    return !size;
}

/* 1 with the media's fields, 0 for a file that is no media, -1 when the disk
 * or a decoder that is off keeps that open. */
static int read_candidate(const char *path, uint32_t size, struct audio_info *ai, struct tags *tg)
{
    for (int i = 0; i < 2; i++) {
        no_decoder = 0;
        if (read_audio(path, ai, tg) >= 0) return 1;
        if (no_decoder || !reads_fully(path, size)) return -1;
    }
    return 0;
}

/* A move keeps its format, byte count and samples. Never transfer history
 * to an arbitrary copy when multiple missing tracks match. */
static int match_renames(void)
{
    int nnew = 0, nrem = 0, *rem, i, f;
    uint16_t *kb, *kb2;
    uint8_t *u16;
    size_t tsave = t_used;
    for (f = 0; f < NF; f++) if (F[f].old < 0) nnew++;
    for (i = 0; i < NOT; i++) if (OT[i].ours && !OT[i].used) nrem++;
    if (!nnew || !nrem) return 0;
    TNEW(rem, nrem * sizeof *rem);
    nrem = 0;
    for (i = 0; i < NOT; i++) if (OT[i].ours && !OT[i].used) rem[nrem++] = i;
    TNEW(u16, 4 * PATHMAX); TNEW(kb, 4 * PATHMAX); TNEW(kb2, 4 * PATHMAX);
    for (f = 0; f < NF; f++) {
        struct tags tg;
        struct audio_info ai;
        uint64_t ns = 0;
        const uint8_t *title;
        const char *base;
        int titlen, fromname, bn, kn;
        if (F[f].old >= 0 || F[f].video) continue;     /* a moved video is added again */
        /* Reading tags opens the file: only for one as large as a missing track. */
        for (i = 0; i < nrem; i++)
            if (rem[i] >= 0 && OT[rem[i]].info->bytes == F[f].size) break;
        if (i == nrem) continue;
        if (stopped()) return stop_sync();
        LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, F[f].path);
        int read = read_candidate(g_path, F[f].size, &ai, &tg);
        if (read < 0) F[f].old = -2;
        if (read <= 0) continue;
        ns = ai.ns;
        pick_title(&F[f], &tg, &title, &titlen, &fromname);
        for (base = F[f].path, bn = 0; F[f].path[bn]; bn++) if (F[f].path[bn] == '/') base = F[f].path + bn + 1;
        bn = (int)LS_STRLEN(base);
        kn = loc_key(u16, u8to16((const uint8_t *)base, bn, u16, 1), kb);
        int match = -1;
        for (i = 0; i < nrem; i++) {
            const struct trk *t;
            const uint8_t *s; uint32_t n;
            int hit = 0;
            if (rem[i] < 0) continue;
            t = &OT[rem[i]];
            if (t->info->samples != ns || t->info->type != ai.filetype ||
                t->info->bytes != F[f].size) continue;
            struct trk candidate = *t;
            size_t saved = t_used;
            if (load_row(&candidate) < 0) return -1;
            t = &candidate;
            if (mhod_find(t->m, t->ml, 2, &s, &n) && n <= 4 * PATHMAX - 2) {
                int on = loc_key(s, n, kb2), ks;
                for (ks = on; ks > 0 && kb2[ks - 1] != ':'; ks--);
                hit = on - ks == kn && u16ieq(kb2 + ks, kb, kn);
            }
            if (!hit && !fromname)
                /* the artist string is the album artist (or, in entries from before version 3,
                   the song's own artist) */
                hit = tag_eq(t, 1, title, titlen, u16) && tag_eq(t, 3, tg.v[T_ALBUM], tg.n[T_ALBUM], u16) &&
                      (tag_eq(t, 4, tg.n[T_ALBUMARTIST] ? tg.v[T_ALBUMARTIST] : tg.v[T_ARTIST],
                              tg.n[T_ALBUMARTIST] ? tg.n[T_ALBUMARTIST] : tg.n[T_ARTIST], u16) ||
                       tag_eq(t, 4, tg.v[T_ARTIST], tg.n[T_ARTIST], u16));
            t_used = saved;
            if (!hit) continue;
            if (match >= 0) { match = -1; break; }
            match = i;
        }
        if (match >= 0) {
            OT[rem[match]].used = 1;
            F[f].old = rem[match];
            F[f].renamed = 1;
            rem[match] = -1;
        }
    }
    /* An unread file may be any track of its size that found no other file.
     * Leave them for a sync that can tell. */
    for (f = 0; f < NF; f++) {
        if (F[f].old != -2) continue;
        int kept = 0;
        for (i = 0; i < nrem; i++) {
            if (rem[i] < 0 || OT[rem[i]].info->bytes != F[f].size) continue;
            if (!OT[rem[i]].used) keep_missing(&OT[rem[i]]);
            kept = 1;
        }
        if (kept) {
            ls_diagnostic("skip unread file as large as a missing track | %s", F[f].path);
            R->skipped++;
        } else F[f].old = -1;
    }
    t_used = tsave;
    return 0;
}

static int not_found(const char *path)
{
    int fd = ls_open_r(path);
    if (fd >= 0) ls_close(fd);
    return fd == LS_MISSING;
}

/* A library file whose absence decides what happens to the library: LS_MISSING
 * only when it is certain. */
int ls_open_known(const char *path)
{
    int fd = ls_open_r(path);
    if (fd != LS_MISSING || ls_absent(path)) return fd;
    ls_diagnostic("not found, but its folder does not confirm it | %s", path);
    return -1;
}

static int missing_file(const char *path)
{
    int fd = ls_open_known(path);
    if (fd >= 0) ls_close(fd);
    return fd == LS_MISSING;
}

/* The scan listed every folder in full or kept the songs of the folder. Open the
 * original path as well: the scan skips some files that still exist. */
static int missing_track(const struct trk *track, const char *moved_to)
{
    const uint8_t *s;
    uint32_t n;
    if (location(track, &s, &n) <= 0 || (n & 1)) return 0;
    size_t root = LS_STRLEN(OP->root), pos = root;
    if (root >= sizeof g_path) return 0;
    LS_MEMCPY(g_path, OP->root, root);
    int paired = 0;
    for (uint32_t i = 0; i < n; i += 2) {
        uint32_t c = g16(s + i);
        if (!c || pos + 6 >= sizeof g_path) return 0;
        if (c >= 0xd800 && c <= 0xdfff) {
            if (c > 0xdbff || i + 4 > n) return 0;
            uint32_t low = g16(s + i + 2);
            if (low < 0xdc00 || low > 0xdfff) return 0;
            /* Check the spelling returned by the native directory iterator
             * as well as standard UTF-8 before confirming a deletion. */
            for (int j = 0; j < 2; j++) {
                uint32_t unit = j ? low : c;
                g_path[pos++] = (char)0xed;
                g_path[pos++] = (char)(0x80 | ((unit >> 6) & 63));
                g_path[pos++] = (char)(0x80 | (unit & 63));
            }
            paired = 1;
            i += 2;
        } else pos += utf8_encode((uint8_t *)g_path + pos, c == ':' ? '/' : c);
    }
    g_path[pos] = 0;
    if (paired) {
        LS_MEMCPY(g_rel, OP->root, root);
        utf8_clean(g_rel + root, sizeof g_rel - root, g_path + root, pos - root);
    }
    if (moved_to) {
        const char *original = g_path + root;
        size_t left = pos - root, right = LS_STRLEN(moved_to);
        while (left && right) {
            uint32_t a, b;
            unsigned x = utf8_next((const uint8_t *)original, left, &a);
            unsigned y = utf8_next((const uint8_t *)moved_to, right, &b);
            if (lc(a) != lc(b)) break;
            original += x;
            moved_to += y;
            left -= x;
            right -= y;
        }
        if (!left && !right) return 1; /* FAT case-only rename */
    }
    if (not_found(g_path) && (!paired || not_found(g_rel))) return 1;
    ls_diagnostic("cannot confirm deletion | %s", g_path);
    return 0;
}

/* ---------------- building entries ---------------- */
static uint32_t mhod_len(uint32_t n16) { return 40 + n16; }
static uint8_t *put_mhod(uint8_t *o, uint32_t type, const uint8_t *s8, int n8, int colon)
{
    uint32_t n = u8to16(s8, n8, o + 40, colon);
    LS_MEMCPY(o, "mhod", 4);
    p32(o + 4, 24); p32(o + 8, 40 + n); p32(o + 12, type);
    p32(o + 16, 0); p32(o + 20, 0); p32(o + 24, 1); p32(o + 28, n); p32(o + 32, 1); p32(o + 36, 0);
    return o + 40 + n;
}
static int u16eq(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)
{
    return an == bn && (!an || !LS_MEMCMP(a, b, an));
}
/* album id for (album, album artist or artist), new mhia if needed */
static int album_for(const uint8_t *al, int aln, const uint8_t *ar, int arn, uint32_t *id)
{
    uint8_t *tk0, *tk1, *k0, *k1, *a, *q;
    uint32_t n0 = u8to16(al, aln, NULL, 0), n1 = u8to16(ar, arn, NULL, 0), len;
    int nm = (aln > 0) + (arn > 0);
    size_t tsave = t_used;
    TNEW(tk0, n0 + 2); TNEW(tk1, n1 + 2);
    u8to16(al, aln, tk0, 0); u8to16(ar, arn, tk1, 0);
    for (int i = ALB[album_bucket(tk0, n0, tk1, n1)]; i >= 0; i = AL[i].next) {
        if (u16eq(AL[i].k[0], AL[i].kn[0], tk0, n0) && u16eq(AL[i].k[1], AL[i].kn[1], tk1, n1)) {
            *id = AL[i].id;
            t_used = tsave;
            return 0;
        }
    }
    if (NAL == CAPAL) { t_used = tsave; return fail("too many albums"); }
    len = 88 + (aln > 0 ? mhod_len(n0) : 0) + (arn > 0 ? mhod_len(n1) : 0);
    NEW(k0, n0 + 2); NEW(k1, n1 + 2);
    LS_MEMCPY(k0, tk0, n0); LS_MEMCPY(k1, tk1, n1);
    t_used = tsave;
    NEW(a, len);
    LS_MEMSET(a, 0, 88);
    *id = album_top + 1;
    LS_MEMCPY(a, "mhia", 4);
    p32(a + 4, 88); p32(a + 8, len); p32(a + 12, nm); p32(a + 16, *id);
    rnd8(a + 20);
    p32(a + 28, 2);
    q = a + 88;
    if (aln > 0) q = put_mhod(q, 200, al, aln, 0);
    if (arn > 0) q = put_mhod(q, 201, ar, arn, 0);
    AL[NAL].p = a; AL[NAL].len = len; AL[NAL].id = *id;
    AL[NAL].k[0] = k0; AL[NAL].kn[0] = n0; AL[NAL].k[1] = k1; AL[NAL].kn[1] = n1;
    album_link(NAL++);
    return 0;
}

/* ---------------- TV episodes ---------------- */
static uint32_t b32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
/* what the iPod's video player needs to know: the sample entries of the video and sound tracks */
struct mp4info { uint32_t vcodec, w, h, prof, lvl, acodec; };
/* length (mvhd), audio rate (stsd mp4a) and, into vi, the codecs, frame size, H.264 profile and level */
static int read_mp4(const char *path, uint32_t *ms, uint32_t *sr, struct mp4info *vi)
{
    uint8_t b[100];
    long p = 0, end;
    int fd = open_media(path), moov = 0;
    *ms = 0; *sr = 0;
    LS_MEMSET(vi, 0, sizeof *vi);
    if (fd < 0) return -1;
    end = ls_fsize(fd);
    while (p + 8 <= end) {
        uint64_t l;
        uint32_t hl = 8;
        if (ls_seek(fd, p) != p || ls_read(fd, b, 16) < 8) break;
        l = b32(b);
        if (l == 1) { l = (uint64_t)b32(b + 8) << 32 | b32(b + 12); hl = 16; }
        else if (l == 0) l = (uint64_t)(end - p);
        if (l < hl || l > (uint64_t)(end - p)) break;
        if (!moov) {
            if (!LS_MEMCMP(b + 4, "moov", 4)) { moov = 1; end = p + (long)l; p += hl; continue; }
        } else if (!LS_MEMCMP(b + 4, "trak", 4) || !LS_MEMCMP(b + 4, "mdia", 4) ||
                   !LS_MEMCMP(b + 4, "minf", 4) || !LS_MEMCMP(b + 4, "stbl", 4)) {
            p += hl;
            continue;
        } else if (!LS_MEMCMP(b + 4, "mvhd", 4) && l >= 40 && ls_seek(fd, p + 8) == p + 8 && ls_read(fd, b, 32) == 32) {
            uint64_t ts = b[0] ? b32(b + 20) : b32(b + 12);
            uint64_t d = b[0] ? (uint64_t)b32(b + 24) << 32 | b32(b + 28) : b32(b + 16);
            if (ts) *ms = (uint32_t)(d * 1000 / ts);
        } else if (!LS_MEMCMP(b + 4, "stsd", 4) && l >= 52 && ls_seek(fd, p + 16) == p + 16) {
            /* the first sample entry: sound {..., rate at +32}, visual {..., width +32, height +34,
               child boxes from +86, avcC: version, profile, compatibility, level} */
            long want = (long)l - 16 > (long)sizeof b ? (long)sizeof b : (long)l - 16;
            long got = ls_read(fd, b, (int)want);
            uint32_t ty = got >= 8 ? b32(b + 4) : 0;
            if (ty == 0x6d703461) {                                   /* mp4a */
                vi->acodec = ty;
                if (got >= 36) *sr = b32(b + 32) >> 16;
            } else if (ty == 0x61766331 || ty == 0x61766333 || ty == 0x6d703476 ||   /* avc1 avc3 mp4v */
                       ty == 0x68766331 || ty == 0x68657631) {         /* hvc1 hev1 */
                vi->vcodec = ty;
                if (got >= 36) { vi->w = (uint32_t)b[32] << 8 | b[33]; vi->h = (uint32_t)b[34] << 8 | b[35]; }
                if (got >= 98 && !LS_MEMCMP(b + 90, "avcC", 4)) { vi->prof = b[95]; vi->lvl = b[97]; }
            } else if (ty == 0x61632d33 || ty == 0x65632d33 || ty == 0x616c6163 ||   /* ac-3 ec-3 alac */
                       ty == 0x4f707573 || ty == 0x664c6143 || ty == 0x2e6d7033) {   /* Opus fLaC .mp3 */
                if (!vi->acodec) vi->acodec = ty;
            }
        }
        p += (long)l;
    }
    ls_close(fd);
    return *ms ? 0 : -1;
}
static int is_num(char c) { return c >= '0' && c <= '9'; }
static uint32_t num_at(const char *s, int n, int *i)
{
    uint32_t v = 0;
    while (*i < n && is_num(s[*i]) && v < 100000) v = v * 10 + (uint32_t)(s[(*i)++] - '0');
    return v;
}
/* /TV Shows/<show>/[Season N/]<name>: season and episode from the folder, SnnEnn or a leading
   number; the rest of the name is the title */
struct tvname { const char *show; int shown; uint32_t season, episode; const char *title; int titlen; };
static void tv_name(const char *path, struct tvname *v)
{
    const char *rel = path + sizeof "/TV Shows";
    const char *last = rel, *dot;
    int n, i;
    LS_MEMSET(v, 0, sizeof *v);
    for (const char *c = rel; *c; c++) if (*c == '/') last = c + 1;
    v->show = rel;
    for (v->shown = 0; rel[v->shown] && rel[v->shown] != '/'; v->shown++);
    if (rel + v->shown + 1 < last) {            /* a folder between the show and the file */
        const char *s = rel + v->shown + 1;
        int sl = (int)(last - 1 - s);
        for (i = 0; i < sl && !is_num(s[i]); i++);
        if (i < sl) v->season = num_at(s, sl, &i);
    }
    for (dot = last + LS_STRLEN(last); dot > last && *dot != '.'; dot--);
    n = (int)(dot - last);
    if (last == rel) v->shown = n;              /* no show folder: the name is the show */
    i = 0;
    for (int k = 0; k + 1 < n; k++)
        if ((last[k] == 'S' || last[k] == 's') && is_num(last[k + 1]) && (!k || !is_num(last[k - 1]))) {
            int j = k + 1;
            uint32_t s = num_at(last, n, &j);
            if (j + 1 < n && (last[j] == 'E' || last[j] == 'e') && is_num(last[j + 1])) {
                j++;
                v->episode = num_at(last, n, &j);
                if (!v->season) v->season = s;
                i = j;
                break;
            }
        }
    if (!i && n && is_num(last[0])) v->episode = num_at(last, n, &i);
    while (i < n && (last[i] == ' ' || last[i] == '-' || last[i] == '.' || last[i] == '_')) i++;
    if (!v->season) v->season = 1;
    v->title = last + i; v->titlen = n - i;
    if (!i) { v->title = last; v->titlen = n; }
}
/* a file the iPod may not play: 0, as a skip, whose reason the caller logs */
static int not_playable(const char *why)
{
    LS_SNPRINTF(skip_reason, sizeof skip_reason, "%s", why);
    return 0;
}
static const char *fourcc(uint32_t v, char *s)
{
    for (int i = 0; i < 4; i++) { char c = (char)(v >> (24 - 8 * i)); s[i] = c >= 32 && c < 127 ? c : '?'; }
    s[4] = 0;
    return s;
}
/* The iPod Classic plays H.264 Baseline up to level 3.0 or MPEG-4 Simple, at most 640x480,
   with AAC sound; a file outside that gets the player's black screen at 0:00 */
static int video_ok(const struct mp4info *vi)
{
    char why[96], cc[5];
    if (!vi->vcodec || !vi->w || !vi->h) return 0;
    if (vi->vcodec != 0x61766331 && vi->vcodec != 0x6d703476) {
        LS_SNPRINTF(why, sizeof why, "video codec %s (the iPod plays H.264 avc1 or MPEG-4 mp4v)", fourcc(vi->vcodec, cc));
        return not_playable(why);
    }
    if (vi->w > 640 || vi->h > 480) {
        LS_SNPRINTF(why, sizeof why, "%ux%u (the iPod plays up to 640x480)", (unsigned)vi->w, (unsigned)vi->h);
        return not_playable(why);
    }
    if (vi->vcodec == 0x61766331 && vi->prof != 66) {
        LS_SNPRINTF(why, sizeof why, "H.264 profile %u (the iPod plays Baseline, 66)", (unsigned)vi->prof);
        return not_playable(why);
    }
    if (vi->vcodec == 0x61766331 && vi->lvl > 30) {
        LS_SNPRINTF(why, sizeof why, "H.264 level %u.%u, above 3.0: may not play", (unsigned)vi->lvl / 10, (unsigned)vi->lvl % 10);
        return not_playable(why);
    }
    if (vi->acodec && vi->acodec != 0x6d703461) {
        LS_SNPRINTF(why, sizeof why, "sound %s (the iPod plays AAC with video): silent", fourcc(vi->acodec, cc));
        return not_playable(why);
    }
    return 1;
}
static int make_video(const struct fent *f, uint32_t id, const struct trk *old)
{
    struct tvname v;
    struct mp4info vi;
    char album[PATHMAX], epid[16], title[24];
    uint32_t ms, sr, aid = 0, n, hl = tmpl_hl;
    int albn, epn, ttn;
    const uint8_t *tt;
    uint8_t *h, *q;
    union { float f; uint32_t u; } fsr;
    struct trk *t = &T[NT];
    static const char ftype[] = "MPEG-4 video file";

    LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, f->path);
    if (read_mp4(g_path, &ms, &sr, &vi) < 0)
        return 0;
    if (sr > 48000) return not_playable("audio rate above 48000 Hz");
    if (!video_ok(&vi))
        return 0;
    tv_name(f->path, &v);
    if (!v.episode) v.episode = (uint32_t)f->ord;   /* no number in the name: its place in the folder */
    tt = (const uint8_t *)v.title; ttn = v.titlen;
    if (!ttn) { ttn = LS_SNPRINTF(title, sizeof title, "Episode %u", (unsigned)v.episode); tt = (const uint8_t *)title; }
    albn = LS_SNPRINTF(album, sizeof album, "%.*s, Season %u", v.shown, v.show, (unsigned)v.season);
    if (albn >= (int)sizeof album) albn = sizeof album - 1;
    epn = LS_SNPRINTF(epid, sizeof epid, "S%02uE%02u", (unsigned)v.season, (unsigned)v.episode);
    if (epn < 0 || epn >= (int)sizeof epid) return 0;
    if (album_for((const uint8_t *)album, albn, (const uint8_t *)v.show, v.shown, &aid) < 0)
        return -1;

    n = mhod_len(u8to16(tt, ttn, NULL, 0))
      + 2 * mhod_len(u8to16((const uint8_t *)v.show, v.shown, NULL, 0))
      + mhod_len(u8to16((const uint8_t *)album, albn, NULL, 0))
      + mhod_len(2 * (uint32_t)epn)
      + mhod_len(2 * (sizeof ftype - 1))
      + mhod_len(u8to16((const uint8_t *)f->path, (int)LS_STRLEN(f->path), NULL, 1));
    if (stage_rows) TNEW(h, hl + n);
    else NEW(h, hl + n);
    LS_MEMSET(h, 0, hl);
    if (!old) {
        uint8_t dbid[8];
        rnd8(dbid);
        LS_MEMCPY(h + 0x70, dbid, 8);
    }
    LS_MEMCPY(h, "mhit", 4);
    p32(h + 4, hl); p32(h + 16, id); p32(h + 20, 1); p32(h + 24, M4V_TYPE);
    p32(h + 32, mac_time(f->mtime));
    p32(h + 36, f->size);
    p32(h + 40, ms);
    p32(h + 44, v.episode);
    p32(h + 56, (uint32_t)((uint64_t)f->size * 8 / (ms ? ms : 1)));
    p32(h + 60, (sr <= 0xffff ? sr : 0) << 16);
    p32(h + 0x68, mac_time(OP->now));
    h[0x78] = 1;
    fsr.f = (float)sr;
    p32(h + 0x88, fsr.u);
    h[0xb1] = 1;                        /* video */
    p32(h + 0xd0, MT_TVSHOW);
    p32(h + 0xd4, v.season);
    p32(h + 0xd8, v.episode);
    p32(h + 0x120, aid);
    LS_MEMCPY(h + 0x124, DB + 0x24, 8);
    p32(h + 0x12c, f->size);
    p32(h + 0x168, 1);
    if (old && old->hl >= 0x164) {
        static const uint16_t keep[][2] = {
            { 0x10, 4 }, { 0x1f, 1 }, { 0x40, 0x1c }, { 0x68, 0x10 }, { 0x79, 1 },
            { 0x7c, 8 }, { 0x9c, 9 }, { 0xb2, 1 }, { 0x160, 4 } };
        for (unsigned j = 0; j < sizeof keep / sizeof keep[0]; j++)
            LS_MEMCPY(h + keep[j][0], old->h + keep[j][0], keep[j][1]);
    }
    if (!h[0xb2]) h[0xb2] = 2;
    p32(h + 0x100, 1);
    if (hl >= 0x1f8) { p32(h + 0x1e0, 0x7f); p32(h + 0x1f4, id + 1); }
    if (hl >= LS_MARK + 16) {
        LS_MEMCPY(h + LS_MARK, "RFS1", 4);
        p16(h + LS_MARK + 4, LS_VER); p32(h + LS_MARK + 8, OP->now);
    }
    /* as iTunes writes an episode; 19 and 20 feed the TV Shows menus */
    q = h + hl;
    q = put_mhod(q, 1, tt, ttn, 0);
    q = put_mhod(q, 4, (const uint8_t *)v.show, v.shown, 0);
    q = put_mhod(q, 3, (const uint8_t *)album, albn, 0);
    q = put_mhod(q, 19, (const uint8_t *)v.show, v.shown, 0);
    q = put_mhod(q, 20, (const uint8_t *)epid, epn, 0);
    q = put_mhod(q, 6, (const uint8_t *)ftype, sizeof ftype - 1, 0);
    q = put_mhod(q, 2, (const uint8_t *)f->path, (int)LS_STRLEN(f->path), 1);
    p32(h + 8, (uint32_t)(q - h));
    p32(h + 12, 7);
    return save_row(t, h);
}

static int needs_art(const struct fent *f, const struct trk *old)
{
    if (!f->cover) return 0;
    const struct imported *row = old->info;
    if (!(row->flags & LS_F_ART_CHECKED)) return 1;
    if (row->art && !(row->flags & LS_F_TRACK_ART)) return 1;
    return !(row->flags & LS_F_EMBEDDED) && f->cover->stamp != row->stamp;
}

struct embedded {
    struct cover image;
    const struct cover *folder;
    uint64_t hash;
    struct embedded *next;
};
static struct embedded *pictures[256];

/* Tags have been copied to the row. Reuse their scratch buffer to compare
 * pictures without retaining image data for the entire library. */
static int embedded_cover(struct fent *f)
{
    if (!picture_size || !f->cover) return 1;
    if (picture_offset > INT32_MAX || picture_size > INT32_MAX - picture_offset) return 0;
    int fd = ls_open_r(g_path);
    if (fd < 0) return 0;
    uint64_t hash = 14695981039346656037ULL;
    uint32_t left = picture_size;
    if (ls_seek(fd, picture_offset) == (long)picture_offset) {
        while (left) {
            long n = ls_read(fd, tagbuf, left < 16384 ? left : 16384);
            if (n <= 0) break;
            if (left == picture_size && f->cover->path && n >= 8 &&
                LS_MEMCMP(tagbuf, "\xff\xd8", 2) && LS_MEMCMP(tagbuf, "\x89PNG\r\n\x1a\n", 8)) {
                ls_close(fd);
                ls_diagnostic("unsupported embedded image, using folder cover | %s", f->path);
                return 1;
            }
            for (long i = 0; i < n; i++) hash = (hash ^ tagbuf[i]) * 1099511628211ULL;
            left -= n;
        }
    }
    if (ls_close(fd) || left) return 0;
    struct embedded **bucket = &pictures[(hash ^ ((uintptr_t)f->cover >> 3)) & 255];
    for (struct embedded *p = *bucket; p; p = p->next) {
        if (p->folder == f->cover && p->hash == hash && p->image.size == picture_size) {
            f->cover = &p->image;
            return 1;
        }
    }
    struct embedded *p = amem(sizeof *p);
    if (!p) return 0;
    *p = (struct embedded){.folder = f->cover, .hash = hash, .next = *bucket,
        .image = {.path = f->path, .offset = picture_offset, .size = picture_size,
                  .stamp = f->cover->stamp, .next = covers}};
    *bucket = p;
    f->cover = covers = &p->image;
    return 1;
}

static void artwork_failed(struct fent *f)
{
    ls_diagnostic("cannot read embedded artwork | %s", f->path);
    R->art_error = "Cannot read embedded artwork";
    f->cover = NULL;
}

/* Retry an earlier failed artwork save without rebuilding the track or its history. */
static int recover_cover(struct fent *f)
{
    struct tags tags;
    struct audio_info ai;
    if (!has_ext(f->path, ".flac") && !has_ext(f->path, ".mp3") &&
        !has_ext(f->path, ".m4a") && !has_ext(f->path, ".m4b") && !has_ext(f->path, ".mp4")) return 1;
    LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, f->path);
    picture_size = 0;
    if (read_audio(g_path, &ai, &tags) < 0) return 0;
    return embedded_cover(f);
}

/* Builds the entry for f as flacsync.py add_track() does. old, if set, is the entry replaced:
   its id, dbid, dates, counts, rating and artwork carry over. Returns 1 added, 0 skipped, -1 error. */
static int make_track(struct fent *f, uint32_t id, const struct trk *old)
{
    struct tags tg;
    struct audio_info ai;
    uint32_t sr = 0, ms, kbps, aid = 0, n, hl = tmpl_hl;
    uint64_t ns = 0;
    const uint8_t *title, *ar, *aa;
    int titlen, arn, aan, yl, fromname, kindlen;
    uint8_t *h, *q;
    union { float f; uint32_t u; } fsr;
    struct trk *t = &T[NT];

    if (f->video) return make_video(f, id, old);
    LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, f->path);
    picture_size = 0;
    if (read_audio(g_path, &ai, &tg) < 0)
        return 0;
    sr = ai.sr;
    ns = ai.ns;
    ms = ai.ms ? ai.ms : (sr ? (uint32_t)(ns * 1000 / sr) : 1000u);
    kbps = ai.kbps ? ai.kbps : (uint32_t)((uint64_t)f->size * 8 / (ms ? ms : 1));
    kindlen = (int)LS_STRLEN(ai.kind);

    pick_title(f, &tg, &title, &titlen, &fromname);
    ar = tg.v[T_ARTIST]; arn = tg.n[T_ARTIST];
    if (!ar || !arn) { ar = tg.v[T_ALBUMARTIST]; arn = tg.n[T_ALBUMARTIST]; }
    if (!ar) arn = 0;
    aa = tg.v[T_ALBUMARTIST]; aan = tg.n[T_ALBUMARTIST];
    if (!aa || !aan) { aa = ar; aan = arn; }
    if (!aa) aan = 0;

    /* Standard iTunesDB mhods: mhod 4 = track artist (fallback album artist),
     * mhod 22 = album artist (when present). Compatible with album-artists.rvx
     * without repurposing mhod 8 (comment). */
    n = mhod_len(u8to16(title, titlen, NULL, 0))
      + mhod_len(u8to16((const uint8_t *)f->path, (int)LS_STRLEN(f->path), NULL, 1))
      + mhod_len(u8to16((const uint8_t *)ai.kind, kindlen, NULL, 0));
    for (int j = 0; j < NTAGS; j++)
        if ((j == T_ALBUM || j == T_GENRE || j == T_COMPOSER) && tg.n[j])
            n += mhod_len(u8to16(tg.v[j], tg.n[j], NULL, 0));
    if (arn) n += mhod_len(u8to16(ar, arn, NULL, 0));
    if (aan) n += mhod_len(u8to16(aa, aan, NULL, 0));
    if (stage_rows) TNEW(h, hl + n);
    else NEW(h, hl + n);
    LS_MEMSET(h, 0, hl);

    if (!old) {
        uint8_t dbid[8];
        rnd8(dbid);
        LS_MEMCPY(h + 0x70, dbid, 8);
    }
    if (album_for(tg.v[T_ALBUM], tg.v[T_ALBUM] ? tg.n[T_ALBUM] : 0, aa, aan, &aid) < 0)
        return -1;

    LS_MEMCPY(h, "mhit", 4);
    p32(h + 4, hl); p32(h + 16, id); p32(h + 20, 1); p32(h + 24, ai.filetype);
    h[28] = ai.vbr; h[29] = ai.mpeg_type;
    p32(h + 32, mac_time(f->mtime));
    p32(h + 36, f->size);
    p32(h + 40, ms);
    p32(h + 44, tag_num(tg.v[T_TRACKNUMBER], tg.n[T_TRACKNUMBER], 0));
    n = tag_num(tg.v[T_TRACKTOTAL], tg.n[T_TRACKTOTAL], 0);
    p32(h + 48, n ? n : tag_num(tg.v[T_TRACKNUMBER], tg.n[T_TRACKNUMBER], 1));
    yl = tg.v[T_DATE] ? first_chars(tg.v[T_DATE], tg.n[T_DATE], 4) : 0;
    p32(h + 52, tag_num(tg.v[T_DATE], yl, 0));
    p32(h + 56, kbps);
    p32(h + 60, (sr <= 0xffff ? sr : 0) << 16);
    p32(h + 0x5c, tag_num(tg.v[T_DISCNUMBER], tg.n[T_DISCNUMBER], 0));
    p32(h + 0x68, mac_time(OP->now));
    h[0x78] = 1;
    fsr.f = (float)sr;
    p32(h + 0x88, fsr.u);
    p64(h + 0xbc, ns);
    p32(h + 0xd0, ai.is_audiobook ? 8u : 1u);
    p32(h + 0x120, aid);
    LS_MEMCPY(h + 0x124, DB + 0x24, 8);
    p32(h + 0x12c, f->size);
    p64(h + 0x134, 0x808080808080ULL);
    p32(h + 0x168, 1);
    if (old && old->hl >= 0x164) {
        /* Keep the play and sync state the iPod and iTunes wrote. */
        static const uint16_t keep[][2] = {
            { 0x10, 4 }, { 0x1f, 1 }, { 0x40, 0x1c }, { 0x68, 0x10 }, { 0x79, 1 },
            { 0x7c, 8 }, { 0x9c, 9 }, { 0xb2, 1 }, { 0x160, 4 } };
        for (unsigned j = 0; j < sizeof keep / sizeof keep[0]; j++)
            LS_MEMCPY(h + keep[j][0], old->h + keep[j][0], keep[j][1]);
    }
    /* Fields as Finder writes them: the unplayed mark, the gapless flag and the tail stamps
       (the loader does not read these, but listed entries carry them). */
    if (!h[0xb2]) h[0xb2] = 2;          /* unplayed, unless the old entry said played */
    p32(h + 0x100, 1);
    if (hl >= 0x1f8) { p32(h + 0x1e0, 0x7f); p32(h + 0x1f4, id + 1); }
    if (hl >= LS_MARK + 16) {
        uint32_t fl = 0;
        if (fromname) fl |= LS_F_FNTITLE;
        if (!tg.n[T_ALBUM]) fl |= LS_F_NOALBUM;
        if (!tg.n[T_ARTIST] && !tg.n[T_ALBUMARTIST]) fl |= LS_F_NOARTIST;
        LS_MEMCPY(h + LS_MARK, "RFS1", 4);
        p16(h + LS_MARK + 4, LS_VER); p16(h + LS_MARK + 6, fl); p32(h + LS_MARK + 8, OP->now);
        if (fl & LS_F_NOALBUM) R->noalbum++;
    }

    q = h + hl;
    q = put_mhod(q, 1, title, titlen, 0);
    n = 1;
    if (arn)                 { q = put_mhod(q, 4, ar, arn, 0); n++; }
    if (aan)                 { q = put_mhod(q, 22, aa, aan, 0); n++; }
    if (tg.n[T_COMPOSER])    { q = put_mhod(q, 12, tg.v[T_COMPOSER], tg.n[T_COMPOSER], 0); n++; }
    if (tg.n[T_ALBUM])       { q = put_mhod(q, 3, tg.v[T_ALBUM], tg.n[T_ALBUM], 0); n++; }
    if (tg.n[T_GENRE])       { q = put_mhod(q, 5, tg.v[T_GENRE], tg.n[T_GENRE], 0); n++; }
    q = put_mhod(q, 6, (const uint8_t *)ai.kind, kindlen, 0); n++;
    q = put_mhod(q, 2, (const uint8_t *)f->path, (int)LS_STRLEN(f->path), 1); n++;
    p32(h + 8, (uint32_t)(q - h));
    p32(h + 12, n);
    if (!embedded_cover(f)) artwork_failed(f);
    return save_row(t, h);
}

/* ---------------- Play Counts ---------------- */
/* Merges the iPod's Play Counts file (one entry per track, in iTunesDB order) into the
   tracks, as libgpod does. Runs before the track order changes. */
static uint32_t count_stride;

static void apply_counts(uint8_t *h, const uint8_t *e)
{
    uint32_t pc = g32(e), lp = g32(e + 4), bm = g32(e + 8);
    if (count_stride >= 16)
        h[0x1f] = (uint8_t)g32(e + 12);
    if (lp)
        p32(h + 0x58, lp);
    if (bm)
        p32(h + 0x6c, bm);
    p32(h + 0x50, g32(h + 0x50) + pc);
    p32(h + 0x54, g32(h + 0x54) + pc);
    if (pc)
        h[0xb2] = 1;
    if (count_stride >= 0x1c) {
        p32(h + 0x9c, g32(h + 0x9c) + g32(e + 20));
        if (g32(e + 24))
            p32(h + 0xa0, g32(e + 24));
    }
}

static int merge_playcounts(const char *path)
{
    int fd = ls_open_known(path);
    if (fd == LS_MISSING) return 0;
    if (fd < 0) {
        ls_diagnostic("open %s code=%d", path, fd);
        return -1;
    }
    long n = ls_fsize(fd);
    uint8_t header[16];
    int ok = n >= 16 && n <= 8 * 1024 * 1024 && ls_read(fd, header, 16) == 16;
    if (!ok || LS_MEMCMP(header, "mhdp", 4)) {
        ls_close(fd);
        return -1;
    }

    uint32_t hl = g32(header + 4), cnt = g32(header + 12);
    count_stride = g32(header + 8);
    uint32_t keep = count_stride < 28 ? count_stride : 28;
    if (hl < 16 || keep < 12 || cnt != (uint32_t)NOT ||
        (uint64_t)hl + (uint64_t)cnt * count_stride > (uint64_t)n) {
        ls_close(fd);
        return -1;
    }
    source.valid = 0;
    struct reader counts = {.fd = fd, .size = n, .data = source.data};
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *e = window_at(&counts, hl + i * count_stride, keep);
        if (!e) {
            ls_close(fd);
            return -1;
        }
        {
            uint8_t *copy = amem(keep);
            if (!copy) {
                ls_close(fd);
                return no_memory();
            }
            LS_MEMCPY(copy, e, keep);
            OT[i].counts = copy;
        }
    }
    return ls_close(fd) ? -1 : 1;
}

/* ---------------- writing (streaming 3-pass: measure, hash58, buffered write) ---------------- */
enum { O_MEASURE = 0, O_HASH = 1, O_WRITE = 2 };
struct fixup { uint32_t off, val; };
static uint32_t fix_capacity;
static int o_mode;
static uint32_t ON;
static int OERR;
static struct fixup *FIX;
static uint32_t NFIX, FIX_I;
static struct h58_ctx o_h58;
static uint8_t o_hash[20];
static uint8_t *o_wbuf;
static uint32_t o_wcap, o_wused;
static int o_wfd;
static int o_nj_have;
static uint32_t o_nj[10];

static int fixup_cmp(const void *a, const void *b)
{
    uint32_t x = ((const struct fixup *)a)->off, y = ((const struct fixup *)b)->off;
    return (x > y) - (x < y);
}
static void ow_raw(const void *d, uint32_t n)
{
    const uint8_t *p = d;
    while (n && !OERR) {
        long chunk = n > 0x40000u ? 0x40000L : (long)n;
        long k = ls_write(o_wfd, p, chunk);
        if (k <= 0) { OERR = 1; return; }
        p += k;
        n -= (uint32_t)k;
    }
}
static void ow_flush(void)
{
    if (o_wused && !OERR) {
        ow_raw(o_wbuf, o_wused);
        o_wused = 0;
    }
}
static void osink(uint32_t pos, const void *d, uint32_t n)
{
    const uint8_t *p = d;
    if (OERR || !n) return;
    if (o_mode == O_HASH) {
        h58_upd(&o_h58, pos, d, n);
        return;
    }
    if (o_mode == O_WRITE) {
        while (n && !OERR) {
            if (o_wused == 0 && p && n >= o_wcap) {
                ow_raw(p, n);
                return;
            }
            uint32_t room = o_wcap - o_wused;
            uint32_t take = n < room ? n : room;
            if (p) { LS_MEMCPY(o_wbuf + o_wused, p, take); p += take; }
            else   { LS_MEMSET(o_wbuf + o_wused, 0, take); }
            o_wused += take;
            n -= take;
            if (o_wused == o_wcap) ow_flush();
        }
    }
}
static void oput(const void *d, uint32_t n)
{
    const uint8_t *p = d;
    if (OERR || !n) return;
    if (o_mode == O_MEASURE) { ON += n; return; }
    while (FIX_I < NFIX && FIX[FIX_I].off + 4 <= ON) FIX_I++;
    if (FIX_I >= NFIX || ON + n <= FIX[FIX_I].off) {
        osink(ON, p, n);
        ON += n;
        return;
    }
    while (n && !OERR) {
        while (FIX_I < NFIX && FIX[FIX_I].off + 4 <= ON) FIX_I++;
        if (FIX_I >= NFIX || ON + n <= FIX[FIX_I].off) {
            osink(ON, p, n);
            ON += n;
            break;
        }
        if (ON < FIX[FIX_I].off) {
            uint32_t pre = FIX[FIX_I].off - ON;
            osink(ON, p, pre);
            ON += pre;
            if (p) p += pre;
            n -= pre;
            continue;
        }
        {
            uint8_t fb[4];
            uint32_t foff = ON - FIX[FIX_I].off;
            uint32_t take = 4 - foff;
            if (take > n) take = n;
            p32(fb, FIX[FIX_I].val);
            osink(ON, fb + foff, take);
            ON += take;
            if (p) p += take;
            n -= take;
        }
    }
}
static void oput32(uint32_t v) { uint8_t b[4]; p32(b, v); oput(b, 4); }
static void ofix32(uint32_t at, uint32_t v)
{
    if (o_mode != O_MEASURE || OERR) return;
    if (NFIX >= fix_capacity) { OERR = 1; return; }
    FIX[NFIX].off = at;
    FIX[NFIX].val = v;
    NFIX++;
}

static void copy_db(uint32_t pos, uint32_t bytes)
{
    if (o_mode == O_MEASURE) {
        oput(NULL, bytes);
        return;
    }
    while (bytes && !OERR) {
        const uint8_t *p = db_at(pos, 1);
        if (!p) {
            OERR = 1;
            return;
        }
        struct reader *r = pos & STAGED_ROW ? &rows : &source;
        uint32_t part = r->base + r->valid - (pos & ~STAGED_ROW);
        if (part > bytes)
            part = bytes;
        oput(p, part);
        pos += part;
        bytes -= part;
    }
}

static void put_album(const struct alb *a)
{
    if (a->p)
        oput(a->p, a->len);
    else
        copy_db(a->offset, a->len);
}

static struct key *KY;
static int sort_st;
static const char *sort_fields(int st)
{
    switch (st) {
    case 3: return "T";
    case 4: return "LDNT";
    case 5: return "RLDNT";
    case 7: return "GRLDNT";
    case 0x12: return "CLDNT";
    case 0x23: case 0x24: return "ALDNT";
    }
    return "";
}
static int scmp(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)
{
    uint32_t i;
    for (i = 0; i + 1 < an && i + 1 < bn; i += 2) {
        uint32_t x = lc(g16(a + i)), y = lc(g16(b + i));
        if (x != y) return x < y ? -1 : 1;
    }
    return (an > bn) - (an < bn);
}
static int idx_cmp(const void *pa, const void *pb)
{
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    const struct key *x = &KY[a], *y = &KY[b];
    for (const char *f = sort_fields(sort_st); *f; f++) {
        int c = 0, i;
        switch (*f) {
        case 'D': if (x->cd != y->cd) return x->cd < y->cd ? -1 : 1; continue;
        case 'N': if (x->tn != y->tn) return x->tn < y->tn ? -1 : 1; continue;
        case 'A': {
            int ix = x->n[5] ? 5 : 2, iy = y->n[5] ? 5 : 2;
            c = scmp(x->s[ix], x->n[ix], y->s[iy], y->n[iy]);
            break; }
        default:
            i = *f == 'T' ? 0 : *f == 'L' ? 1 : *f == 'R' ? 2 : *f == 'G' ? 3 : 4;
            c = scmp(x->s[i], x->n[i], y->s[i], y->n[i]);
        }
        if (c) return c;
    }
    return (a > b) - (a < b);   /* stable, like Python's sort */
}
static uint32_t letter(const struct key *k, int st)
{
    int i = st == 3 ? 0 : st == 4 ? 1 : st == 5 ? 2 : st == 7 ? 3 : st == 0x12 ? 4 : -1;
    if (i < 0) return 0;
    for (uint32_t o = 0; o + 1 < k->n[i]; o += 2) {
        uint32_t c = g16(k->s[i] + o);
        if (c >= 0xd800 && c <= 0xdbff && o + 3 < k->n[i]) {
            c = 0x10000 + ((c - 0xd800) << 10) + (g16(k->s[i] + o + 2) - 0xdc00);
            o += 2;
        }
        if (is_alnum(c)) return is_digit(c) ? 0 : (uc(c) & 0xffff);
    }
    return 0;
}
static int put_index(int si, int st, uint32_t *ix)
{
    uint32_t nj = 0, L = 0, i;
    int has53 = (st == 3 || st == 5 || st == 4 || st == 7 || st == 0x12 || st == 0x1d);
    if (o_mode == O_MEASURE) {
        ON += 4u * (uint32_t)NT + 72u;
        if (!has53) return 0;
        if (!o_nj_have) {
            if (!*sort_fields(st)) {
                nj = NT ? 1u : 0u;
            } else {
                for (i = 0; i < (uint32_t)NT; i++) ix[i] = i;
                sort_st = st;
                ls_qsort(ix, NT, sizeof *ix, idx_cmp);
                for (i = 0; i < (uint32_t)NT; i++) {
                    uint32_t l = letter(&KY[ix[i]], st);
                    if (!i || l != L) { nj++; L = l; }
                }
            }
            o_nj[si] = nj;
        }
        ON += 12u * o_nj[si] + 40u;
        return 0;
    }
    if (st != 0x24) {   /* 0x24 immediately follows 0x23 with identical sort order "ALDNT" */
        for (i = 0; i < (uint32_t)NT; i++) ix[i] = i;
        sort_st = st;
        if (*sort_fields(st))
            ls_qsort(ix, NT, sizeof *ix, idx_cmp);
    }
    oput("mhod", 4); oput32(24); oput32(4 * NT + 72); oput32(52); oput32(0); oput32(0);
    oput32(st); oput32(NT); oput(NULL, 40);
    for (i = 0; i < (uint32_t)NT; ) {
        uint8_t chunk[256];
        uint32_t k = 0;
        while (i < (uint32_t)NT && k < 64) { p32(chunk + k * 4, ix[i++]); k++; }
        oput(chunk, k * 4);
    }
    if (!has53)
        return 0;
    for (i = 0; i < (uint32_t)NT; i++) {
        uint32_t l = letter(&KY[ix[i]], st);
        if (!i || l != L) { nj++; L = l; }
    }
    oput("mhod", 4); oput32(24); oput32(12 * nj + 40); oput32(53); oput32(0); oput32(0);
    oput32(st); oput32(nj); oput(NULL, 8);
    for (i = 0; i < (uint32_t)NT; ) {
        uint32_t j = i;
        L = letter(&KY[ix[i]], st);
        while (j < (uint32_t)NT && letter(&KY[ix[j]], st) == L) j++;
        uint8_t e[12];
        p16(e, L); p16(e + 2, 0); p32(e + 4, i); p32(e + 8, j - i);
        oput(e, 12);
        i = j;
    }
    return 0;
}

struct mip {
    uint32_t id, pos, len, iid;
};
static struct mip *MP;
static int mip_cmp(const void *a, const void *b)
{
    const struct mip *x = a, *y = b;
    if (x->id != y->id) return x->id < y->id ? -1 : 1;
    return (x->pos > y->pos) - (x->pos < y->pos);
}

struct playlist {
    uint32_t pos, len, hl, metadata, items;
    uint8_t header[40];
};

static int read_playlist(struct playlist *pl, uint32_t pos, uint32_t end)
{
    if (end - pos < 40 || db_copy(pos, pl->header, 40) < 0)
        return fail("playlist bad");
    pl->pos = pos;
    pl->len = g32(pl->header + 8);
    pl->hl = g32(pl->header + 4);
    pl->metadata = g32(pl->header + 12);
    pl->items = g32(pl->header + 16);
    if (pl->hl < 40 || pl->hl > pl->len || pl->len > end - pos ||
        pl->metadata > (pl->len - pl->hl) / 16 || pl->items > (pl->len - pl->hl) / 28)
        return fail("playlist size bad");
    return 0;
}

static const uint8_t *child(uint32_t pos, uint32_t end, uint32_t min)
{
    if (pos > end || end - pos < min)
        return NULL;
    const uint8_t *h = db_at(pos, min);
    if (!h || g32(h + 8) < min || g32(h + 8) > end - pos)
        return NULL;
    return h;
}

static int playlist_limits(uint32_t *max_items)
{
    *max_items = item_base = 0;
    for (int s = 0; s < NS; s++) {
        if (S[s].type != 2 && S[s].type != 3)
            continue;
        uint32_t pos = S[s].body + S[s].list;
        for (uint32_t i = 0; i < S[s].count; i++) {
            struct playlist pl;
            if (read_playlist(&pl, pos, S[s].body + S[s].bl) < 0)
                return -1;
            if (pl.header[20] == 1 && pl.items > *max_items)
                *max_items = pl.items;
            uint32_t off = pos + pl.hl;
            pos += pl.len;
            for (uint32_t k = 0; k < pl.metadata + pl.items; k++) {
                int item = k >= pl.metadata;
                const uint8_t *h = child(off, pos, item ? 28 : 16);
                if (!h || (item && LS_MEMCMP(h, "mhip", 4)))
                    return fail("playlist item bad");
                if (item && g32(h + 20) > item_base)
                    item_base = g32(h + 20);
                off += g32(h + 8);
            }
        }
    }
    return 0;
}

static int put_desktop_playlist(const struct playlist *pl)
{
    uint32_t start = pl->pos, pos = start + pl->hl, end = start + pl->len;
    for (uint32_t i = 0; i < pl->metadata + pl->items; i++) {
        int item = i >= pl->metadata;
        const uint8_t *h = child(pos, end, item ? 28 : 16);
        if (!h)
            return fail("playlist item bad");
        uint32_t len = g32(h + 8);
        if (item && !g32(h + 20)) {
            if (next_item == UINT32_MAX) return fail("playlist item IDs exhausted");
            copy_db(start, pos + 20 - start);
            oput32(++next_item);
            start = pos + 24;
        }
        pos += len;
    }
    copy_db(start, end - start);
    return 0;
}

/* Reuse the master's first item layout when inserting a track. */
static struct mip pattern;

static int put_item(const struct mip *item, const struct trk *track, uint32_t iid)
{
    uint8_t local[120];
    size_t saved = t_used;
    uint8_t *buf = local;
    uint32_t len = item->len;
    if (len) {
        if (len > sizeof local) {
            TNEW(buf, len);
        }
        if (db_copy(item->pos, buf, len) < 0)
            return -1;
    } else {
        len = sizeof local;
        LS_MEMSET(buf, 0, len);
        LS_MEMCPY(buf, "mhip", 4);
        p32(buf + 4, 76);
        p32(buf + 8, len);
        p32(buf + 12, 1);
        p32(buf + 28, mac_time(OP->now));
        LS_MEMCPY(buf + 76, "mhod", 4);
        p32(buf + 80, 24);
        p32(buf + 84, 44);
        p32(buf + 88, 100);
    }
    p32(buf + 20, iid);
    if (track) {
        p32(buf + 24, track->id);
        LS_MEMCPY(buf + 44, track->dbid, 8);
    }
    if (g32(buf + 4) <= len - 28)
        p32(buf + g32(buf + 4) + 24, iid);
    oput(buf, len);
    t_used = saved;
    return 0;
}

static int put_master(const struct playlist *pl, uint32_t *ix)
{
    static const int sorts[] = {3, 5, 4, 7, 0x12, 0x23, 0x24, 0x1d, 0x1e, 0x1f};
    uint32_t pos = pl->pos + pl->hl, end = pl->pos + pl->len, start = ON, kept = 0;
    copy_db(pl->pos, pl->hl);
    for (uint32_t i = 0; i < pl->metadata; i++) {
        const uint8_t *h = child(pos, end, 16);
        if (!h)
            return fail("master playlist bad");
        uint32_t len = g32(h + 8), type = g32(h + 12);
        if (type != 52 && type != 53) {
            copy_db(pos, len);
            kept++;
        }
        pos += len;
    }
    for (int i = 0; i < 10; i++)
        put_index(i, sorts[i], ix);
    if (o_mode == O_MEASURE)
        o_nj_have = 1;

    pattern = (struct mip){0};
    for (uint32_t i = 0; i < pl->items; i++) {
        const uint8_t *h = child(pos, end, 28);
        if (!h)
            return fail("playlist item bad");
        uint32_t len = g32(h + 8);
        MP[i] = (struct mip){g32(h + 24), pos, len, g32(h + 20)};
        if (!i && len >= 52 && g32(h + 4) >= 28 && g32(h + 4) <= len - 28)
            pattern = MP[i];
        pos += len;
    }

    ls_qsort(MP, pl->items, sizeof *MP, mip_cmp);
    uint32_t cursor = 0, max_seen = 0;
    for (int t = 0; t < NT; t++) {
        while (cursor < pl->items && MP[cursor].id <= T[t].id)
            cursor++;
        const struct mip *old = cursor ? &MP[cursor - 1] : NULL;
        int found = old && old->id == T[t].id;
        uint32_t iid = found ? old->iid : 0;
        if (iid && iid <= max_seen) {
            for (int j = 0; j < t; j++)
                if (ix[j] == iid) {
                    iid = 0;
                    break;
                }
        }
        if (iid)
            copy_db(old->pos, old->len);
        else {
            if (next_item == UINT32_MAX)
                return fail("playlist item IDs exhausted");
            iid = ++next_item;
            if (put_item(found ? old : &pattern, found ? NULL : &T[t], iid) < 0)
                return -1;
        }
        if (iid > max_seen)
            max_seen = iid;
        ix[t] = iid;
    }
    ofix32(start + 8, ON - start);
    ofix32(start + 12, kept + 16);
    ofix32(start + 16, NT);
    return 0;
}

/* ---------------- playlists ---------------- */
/* Separate tags let us protect playlists if one of the two roots is unreadable.
 * The timestamp field holds the file's mtime. "#" lines are skipped ("#PLAYLIST:name" sets the
 * name). Paths may start with /<HDD0> and may use backslashes. Tracks are matched by location. */
#define PL_TAG   0x52465331u
#define PL_MUSIC 0x52465332u
#define MAXPL    4096

static int managed_playlist(uint32_t tag)
{
    return tag == PL_TAG || tag == PL_MUSIC;
}

#define PLBUF 8192
#define PL_ITEMS 32768

struct plf {
    const char *path;
    const char *name;
    int nameln;
    uint32_t mtime, size;
    uint64_t id;
    uint8_t existing, seen, deferred;
    int ntix;
    uint32_t *tix;
    const char **members;
};
static struct plf *PL;
static int NPL, pl_cap, pl_changed, pl_missing, music_missing;

static int reserve_playlist(void)
{
    if (NPL < pl_cap) return 0;
    struct plf *next;
    pl_cap = pl_cap ? pl_cap * 2 : 16;
    NEW(next, pl_cap * sizeof *next);
    if (NPL) LS_MEMCPY(next, PL, NPL * sizeof *next);
    PL = next;
    return 0;
}

static uint64_t pl_id(const char *path)
{
    uint64_t h = 14695981039346656037ULL;
    for (; *path; path++) { h ^= (uint8_t)*path; h *= 1099511628211ULL; }
    return (h & 0xffffffffULL) | (uint64_t)(playlists_only ? PL_TAG : PL_MUSIC) << 32;
}
static int is_m3u(const char *n)
{
    size_t l = LS_STRLEN(n);
    if (n[0] == '.' && n[1] == '_') return 0;
    if (l > 4 && (n[l - 4] | 32) == '.' && (n[l - 3] | 32) == 'm' && n[l - 2] == '3' && (n[l - 1] | 32) == 'u') return 4;
    if (l > 5 && n[l - 5] == '.' && (n[l - 4] | 32) == 'm' && n[l - 3] == '3' && (n[l - 2] | 32) == 'u' && n[l - 1] == '8') return 5;
    return 0;
}
static int plf_cmp(const void *a, const void *b)
{
    const uint8_t *x = (const uint8_t *)((const struct plf *)a)->path, *y = (const uint8_t *)((const struct plf *)b)->path;
    while (*x && *x == *y) { x++; y++; }
    return (int)*x - (int)*y;
}
static int add_playlist(const de_t *e, int ext)
{
    if (NPL == MAXPL) {
        ls_diagnostic("playlist limit %d | %s/%s", MAXPL, g_rel, e->name);
        if (playlists_only) partial_lists = 1;
        else partial_music = 1;
        R->deferred_playlists++;
        return 0;
    }
    if (reserve_playlist() < 0) return -1;
    size_t n = LS_STRLEN(e->name), cap = LS_STRLEN(g_rel) + n + 2;
    char *path, *name;
    NEW(path, cap);
    NEW(name, n - ext + 1);
    LS_SNPRINTF(path, cap, "%s/%s", g_rel, e->name);
    LS_MEMCPY(name, e->name, n - ext);
    name[n - ext] = 0;
    PL[NPL++] = (struct plf){.path = path, .name = name, .nameln = (int)n - ext,
                            .mtime = e->mtime, .size = e->size, .id = pl_id(path)};
    return 0;
}

/* A named folder under Music/Playlists contributes its direct songs in
 * filename order. An explicit M3U in the same folder takes precedence. */
static int folder_playlist(const char **members, int count)
{
    if (NPL == MAXPL) {
        partial_music = 1;
        R->deferred_playlists++;
        ls_diagnostic("playlist limit %d | %s", MAXPL, g_rel);
        return 0;
    }
    if (reserve_playlist() < 0) return -1;
    char *path;
    size_t len = LS_STRLEN(g_rel);
    NEW(path, len + 1);
    LS_MEMCPY(path, g_rel, len + 1);
    size_t base = len;
    while (base && path[base - 1] != '/') base--;
    uint32_t stamp = 2166136261u;
    for (int i = 0; i < count; i++)
        stamp = (stamp ^ (uint32_t)pl_id(members[i])) * 16777619u;
    PL[NPL++] = (struct plf){.path = path, .name = path + base, .nameln = (int)(len - base),
        .mtime = stamp | 1, .size = count, .id = pl_id(path), .members = members};
    R->folder_playlists++;
    return 0;
}

/* Count pending changes so a failed playlist alone won't force a database rewrite. */
static int pl_check(void)
{
    for (int s = 0; s < NS; s++) {
        if (S[s].type != 3)
            continue;
        uint32_t pos = S[s].body + S[s].list;
        for (uint32_t k = 0; k < S[s].count; k++) {
            struct playlist pl;
            if (read_playlist(&pl, pos, S[s].body + S[s].bl) < 0)
                return -1;
            pos += pl.len;
            if (pl.header[20] == 1 || !managed_playlist(g32(pl.header + 32)))
                continue;
            uint64_t id = g64(pl.header + 28);
            int found = 0;
            for (int i = 0; i < NPL; i++) {
                if (PL[i].id != id)
                    continue;
                found = 1;
                PL[i].existing = 1;
                PL[i].ntix = pl.items;
                uint32_t stamp = g32(pl.header + 24);
                PL[i].seen = stamp && stamp == mac_time(PL[i].mtime);
            }
            if (!found) {
                if (g32(pl.header + 32) == PL_TAG && pl_missing) {
                    dir_failure("/Playlists");
                    return fail("cannot open /Playlists");
                }
                if (g32(pl.header + 32) == PL_MUSIC && music_missing)
                    return fail("cannot open /Music");
                /* Managed playlists store a path hash only. When the scan is
                 * incomplete, keep unmatched IDs from that root until retry. */
                if (g32(pl.header + 32) == PL_TAG ? partial_lists : partial_music) {
                    if (reserve_playlist() < 0) return -1;
                    PL[NPL++] = (struct plf){.id = id, .ntix = pl.items, .existing = 1,
                                             .seen = 1, .deferred = 1};
                    R->deferred_playlists++;
                } else pl_changed++;
            }
        }
    }
    for (int i = 0; i < NPL; i++)
        if (!PL[i].seen)
            pl_changed++;
    return 0;
}
/* Resolve separators and dot components without following a path above the volume. */
static int playlist_path(char *out, const char *base, size_t len, const char *line)
{
    LS_MEMCPY(out, base, len);
    while (*line) {
        if (*line == '/' || *line == '\\') { line++; continue; }
        const char *start = line;
        while (*line && *line != '/' && *line != '\\') line++;
        size_t n = line - start;
        if (n == 1 && start[0] == '.') continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            if (!len) return 0;
            while (len && out[--len] != '/');
            continue;
        }
        if (len + n + 2 > PATHMAX) return 0;
        out[len++] = '/';
        LS_MEMCPY(out + len, start, n);
        len += n;
    }
    out[len] = 0;
    return len != 0;
}

struct playlist_reader {
    struct path_index *idx;
    uint32_t *items;
    int count, legacy;
    size_t dirlen;
    char line[PATHMAX], converted[PATHMAX], path[PATHMAX], title[256];
    uint8_t bytes[PLBUF];
};

/* Legacy M3U has no encoding marker. Only fall back to Windows-1252 on
 * invalid UTF-8 lines, never for a BOM or M3U8. */
static char *playlist_text(struct playlist_reader *r, char *line)
{
    static const uint16_t windows[32] = {
        0x20ac,0xfffd,0x201a,0x192,0x201e,0x2026,0x2020,0x2021,
        0x2c6,0x2030,0x160,0x2039,0x152,0xfffd,0x17d,0xfffd,
        0xfffd,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
        0x2dc,0x2122,0x161,0x203a,0x153,0xfffd,0x17e,0x178
    };
    const uint8_t *s = (const uint8_t *)line;
    size_t len = LS_STRLEN(line);
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        unsigned n = utf8_next(s + i, len - i, &cp);
        if (cp == 0xfffd && !(n == 3 && s[i] == 0xef)) {
            if (!r->legacy) return NULL;
            size_t out = 0;
            for (size_t j = 0; j < len; j++) {
                uint32_t c = s[j];
                if (c >= 0x80 && c < 0xa0) c = windows[c - 0x80];
                if (c == 0xfffd || out + 4 > sizeof r->converted) return NULL;
                out += utf8_encode((uint8_t *)r->converted + out, c);
            }
            r->converted[out] = 0;
            return r->converted;
        }
        i += n;
    }
    return line;
}

/* Return positive for a playlist to retry, negative for a database error. */
static int playlist_line(struct playlist_reader *r, const struct plf *pl, size_t len)
{
    while (len && (r->line[len - 1] == ' ' || r->line[len - 1] == '\t')) len--;
    if (!len) return 0;
    r->line[len] = 0;
    char *line = r->line;
    if (*line == '#' && (len < 11 || LS_MEMCMP(line, "#PLAYLIST:", 10))) return 0;
    line = playlist_text(r, line);
    if (!line) {
        ls_diagnostic("skip playlist invalid text | %s", pl->path);
        return 1;
    }
    if (*line == '#') {
        utf8_clean(r->title, sizeof r->title, line + 10, LS_STRLEN(line + 10));
        return 0;
    }
    if (len >= 7 && !LS_MEMCMP(line, "/<HDD0>", 7)) line += 7;
    if (lc((uint8_t)*line) >= 'a' && lc((uint8_t)*line) <= 'z' && line[1] == ':' &&
        (line[2] == '/' || line[2] == '\\')) line += 2;
    int absolute = *line == '/' || *line == '\\', track = -1;
    if (playlist_path(r->path, pl->path, absolute ? 0 : r->dirlen, line) &&
        lookup_path(r->idx, path_key(r->path, r->idx->key), &track) < 0) return -1;
    if (track < 0 && !absolute && playlist_path(r->path, "/Music", 6, line) &&
        lookup_path(r->idx, path_key(r->path, r->idx->key), &track) < 0) return -1;
    if (track < 0) {
        R->unmatched++;
        ls_diagnostic("playlist %s | unresolved | %s", pl->path, line);
    } else if (r->count == PL_ITEMS) {
        ls_diagnostic("skip playlist exceeds %d playable entries | %s", PL_ITEMS, pl->path);
        return 1;
    } else r->items[r->count++] = (uint32_t)track;
    return 0;
}

static int stream_playlist(struct playlist_reader *r, const struct plf *pl, int fd)
{
    size_t len = 0;
    r->count = 0;
    r->title[0] = 0;
    r->legacy = is_m3u(pl->path) == 4;
    r->dirlen = LS_STRLEN(pl->path);
    while (r->dirlen && pl->path[--r->dirlen] != '/');
    for (uint32_t off = 0; off < pl->size;) {
        uint32_t want = pl->size - off;
        if (want > PLBUF) want = PLBUF;
        long n = ls_read(fd, r->bytes, want);
        if (n != (long)want) {
            ls_diagnostic("skip playlist read got=%d expected=%u offset=%u | %s", (int)n, want, off, pl->path);
            return 1;
        }
        long i = 0;
        if (!off && n >= 3 && !LS_MEMCMP(r->bytes, "\xef\xbb\xbf", 3)) {
            r->legacy = 0;
            i = 3;
        }
        for (; i < n; i++) {
            uint8_t c = r->bytes[i];
            if (c == '\n' || c == '\r') {
                int rc = playlist_line(r, pl, len);
                if (rc) return rc;
                len = 0;
            } else if (!c || len + 1 >= sizeof r->line) {
                if (c && len && r->line[0] == '#') continue;
                ls_diagnostic("skip playlist %s | %s", c ? "line too long" : "contains NUL", pl->path);
                return 1;
            } else r->line[len++] = (char)c;
        }
        off += want;
    }
    return playlist_line(r, pl, len);
}

static int read_m3u(struct plf *pl, struct playlist_reader *r)
{
    LS_SNPRINTF(g_path, sizeof g_path, "%s%s", OP->root, pl->path);
    ls_diagnostic("playlist %s bytes=%u", pl->path, pl->size);
    int fd = ls_open_r(g_path);
#ifdef __arm__
    if (fd == LS_MISSING && sync_playlist_alias(g_path, sizeof g_path, pl->size)) {
        ls_diagnostic("retry playlist via FAT short name | %s", g_path);
        fd = ls_open_r(g_path);
    }
#endif
    if (fd < 0) {
        ls_diagnostic("skip playlist open code=%d | %s", fd, pl->path);
        return 1;
    }
    int before = R->unmatched;
    int rc = stream_playlist(r, pl, fd);
    ls_close(fd);
    if (rc) return rc;
    if (pl->existing && pl->ntix && !r->count && R->unmatched > before) {
        ls_diagnostic("no entries matched, keeping previous playlist | %s", pl->path);
        return 1;
    }
    if (*r->title) {
        size_t len = LS_STRLEN(r->title);
        char *title;
        NEW(title, len + 1);
        LS_MEMCPY(title, r->title, len + 1);
        pl->name = title;
        pl->nameln = (int)len;
    }
    pl->ntix = r->count;
    if (r->count) {
        NEW(pl->tix, r->count * sizeof *pl->tix);
        LS_MEMCPY(pl->tix, r->items, r->count * sizeof *pl->tix);
    }
    return 0;
}

static int pl_resolve(void)
{
    struct path_index idx;
    struct playlist_reader *r;
    size_t tsave = t_used;
    if (!NPL) return 0;
    if (index_paths(&idx, T, NT) < 0) return -1;
    TNEW(r, sizeof *r);
    r->idx = &idx;
    for (int i = 0; i < NPL; i++) {
        if (PL[i].deferred) continue;
        struct plf *pl = &PL[i];
        if (pl->members) {
            pl->ntix = 0;
            NEW(pl->tix, pl->size * sizeof *pl->tix);
            for (uint32_t j = 0; j < pl->size; j++) {
                int track;
                if (lookup_path(&idx, path_key(pl->members[j], idx.key), &track) < 0) return -1;
                if (track >= 0) pl->tix[pl->ntix++] = track;
                else R->unmatched++;
            }
            ls_diagnostic("folder playlist %s tracks=%d/%u", pl->path, pl->ntix, pl->size);
            continue;
        }
        size_t saved = t_used;
        uint32_t count = PL[i].size / 2 + 1;
        if (count > PL_ITEMS) count = PL_ITEMS;
        TNEW(r->items, count * sizeof *r->items);
        int rc = read_m3u(&PL[i], r);
        t_used = saved;
        if (rc < 0) return -1;
        if (rc) {
            PL[i].deferred = 1;
            R->deferred_playlists++;
            if (!PL[i].existing) R->playlists--;
            if (!PL[i].seen) pl_changed--;
        }
    }
    t_used = tsave;
    return 0;
}

/* Keep the last good playlist, dropping removed tracks. A zero timestamp forces
 * another read even when the file's modification time hasn't changed. */
static int put_deferred_playlist(const struct playlist *pl)
{
    uint32_t start = ON, pos = pl->pos + pl->hl, end = pl->pos + pl->len, kept = 0;
    for (uint32_t i = 0; i < pl->metadata; i++) {
        const uint8_t *h = child(pos, end, 16);
        if (!h) return fail("playlist metadata bad");
        pos += g32(h + 8);
    }
    copy_db(pl->pos, pos - pl->pos);
    for (uint32_t i = 0; i < pl->items; i++) {
        const uint8_t *h = child(pos, end, 28);
        if (!h) return fail("playlist item bad");
        uint32_t len = g32(h + 8), id = g32(h + 24);
        int lo = 0, hi = NT;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (T[mid].id < id) lo = mid + 1;
            else hi = mid;
        }
        if (lo < NT && T[lo].id == id) {
            copy_db(pos, len);
            kept++;
        }
        pos += len;
    }
    ofix32(start + 8, ON - start);
    ofix32(start + 16, kept);
    ofix32(start + 24, 0);
    return 0;
}

/* Writes one of our playlists, using the master's item layout. */
static int put_playlist(const struct playlist *master, const struct plf *pl)
{
    uint32_t pos = master->pos + master->hl, start = ON, kept = 1;
    uint8_t namebuf[40 + 2 * 256], header[40];
    LS_MEMCPY(header, master->header, sizeof header);
    header[20] = 0;
    p32(header + 16, pl->ntix);
    p32(header + 24, mac_time(pl->mtime));
    p32(header + 28, (uint32_t)pl->id);
    p32(header + 32, (uint32_t)(pl->id >> 32));
    oput(header, sizeof header);
    copy_db(master->pos + 40, master->hl - 40);
    if (master->hl >= 0x4c) {
        /* Classic repeats the playlist ID in the extended header. */
        ofix32(start + 0x44, (uint32_t)pl->id);
        ofix32(start + 0x48, (uint32_t)(pl->id >> 32));
    }
    uint8_t *end = put_mhod(namebuf, 1, (const uint8_t *)pl->name,
                            pl->nameln > 255 ? 255 : pl->nameln, 0);
    oput(namebuf, end - namebuf);
    for (uint32_t i = 0; i < master->metadata; i++) {
        const uint8_t *h = child(pos, master->pos + master->len, 16);
        if (!h)
            return fail("master playlist bad");
        uint32_t len = g32(h + 8), type = g32(h + 12);
        if (type == 100 || type == 102) {
            copy_db(pos, len);
            kept++;
        }
        pos += len;
    }
    for (int k = 0; k < pl->ntix; k++) {
        if (next_item == UINT32_MAX)
            return fail("playlist item IDs exhausted");
        if (put_item(&pattern, &T[pl->tix[k]], ++next_item) < 0)
            return -1;
    }
    ofix32(start + 8, ON - start);
    ofix32(start + 12, kept);
    return 0;
}

/* ---------------- verifying an image ---------------- */
/* Checks the rules the OS relies on before a new image replaces the old database: lengths,
   string order, unique ids, existing albums, sort indexes that are permutations with contiguous
   letter tables, playlist items that match the track list, item ids unique per section.
   Stops at the first violation. */
struct vs { uint8_t *b; size_t n, u; };
static void *vmem(struct vs *v, size_t n)
{
    void *p;
    n = (n + 7) & ~(size_t)7;
    if (n > v->n - v->u) return NULL;
    p = v->b + v->u; v->u += n;
    return p;
}
static int u32cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return (x > y) - (x < y); }
static int u64cmp(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return (x > y) - (x < y); }
static int vfail(char *msg, size_t sz, const char *what, uint32_t at)
{
    LS_SNPRINTF(msg, sz, "verify: %s at 0x%x", what, (unsigned)at);
    return -1;
}
static int in_sorted(const uint32_t *a, uint32_t n, uint32_t v)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (a[m] < v) lo = m + 1; else hi = m; }
    return lo < n && a[lo] == v;
}
#define VF(cond, what, at) do { if (cond) return vfail(msg, msgsz, what, (uint32_t)(at)); } while (0)
int ls_verify(const uint8_t *db, uint32_t len, const uint8_t fwid[8], int marker, int legacy_ok, int npl,
              void *mem, size_t memsz, char *msg, size_t msgsz)
{
    struct vs v = { mem, memsz, 0 };
    uint32_t o, hl, nt = 0, na = 0, *ids = 0, *sids = 0, *aids = 0, *sorted_a = 0;
    uint64_t *dbids = 0;
    uint8_t *aref = 0;
    int legacy = 0, nsec = 0;
    static const uint32_t SORTS[10] = { 3, 5, 4, 7, 0x12, 0x23, 0x24, 0x1d, 0x1e, 0x1f };

    VF(len < 0x100 || LS_MEMCMP(db, "mhbd", 4), "no mhbd header", 0);
    hl = g32(db + 4);
    VF(hl < 0x6c || hl > len || g32(db + 8) != len, "header length", 4);
    VF(g16(db + 0x30) != 1, "header +0x30", 0x30);
    if (fwid) {
        uint8_t hs[20];
        ls_hash58(fwid, db, len, hs);
        VF(LS_MEMCMP(hs, db + 0x58, 20), "signature", 0x58);
    }
    /* pass 1: the section chain, the album list */
    for (o = hl; o < len; nsec++) {
        uint32_t shl, stl, type;
        VF(o + 16 > len || LS_MEMCMP(db + o, "mhsd", 4), "section header", o);
        shl = g32(db + o + 4); stl = g32(db + o + 8); type = g32(db + o + 12);
        VF(shl < 16 || stl < shl || stl > len - o, "section length", o);
        if (type == 4) {
            uint32_t b = o + shl, p, n;
            VF(stl - shl < 12 || LS_MEMCMP(db + b, "mhla", 4), "album list header", b);
            VF(aids != 0, "two album lists", b);
            p = b + g32(db + b + 4); n = g32(db + b + 8);
            aids = vmem(&v, (n + 1) * 4); sorted_a = vmem(&v, (n + 1) * 4); aref = vmem(&v, n + 1);
            VF(!aref, "out of memory", 0);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t ahl, atl;
                VF(p + 32 > o + stl || LS_MEMCMP(db + p, "mhia", 4), "album header", p);
                ahl = g32(db + p + 4); atl = g32(db + p + 8);
                VF(ahl < 32 || atl < ahl || atl > o + stl - p, "album length", p);
                aids[k] = sorted_a[k] = g32(db + p + 16); aref[k] = 0;
                VF(!aids[k], "album id 0", p);
                p += atl;
            }
            na = n;
            ls_qsort(sorted_a, na, 4, u32cmp);
            for (uint32_t k = 1; k < na; k++) VF(sorted_a[k] == sorted_a[k - 1], "duplicate album id", b);
        }
        o += stl;
    }
    VF(o != len, "sections don't cover the file", o);
    /* pass 2: the tracks */
    for (o = hl; o < len; ) {
        uint32_t shl = g32(db + o + 4), stl = g32(db + o + 8), type = g32(db + o + 12);
        if (type == 1) {
            uint32_t b = o + shl, p, n;
            VF(stl - shl < 12 || LS_MEMCMP(db + b, "mhlt", 4), "track list header", b);
            VF(ids != 0, "two track lists", b);
            p = b + g32(db + b + 4); n = g32(db + b + 8);
            ids = vmem(&v, (n + 1) * 4); sids = vmem(&v, (n + 1) * 4); dbids = vmem(&v, (n + 1) * 8);
            VF(!dbids, "out of memory", 0);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t thl, ttl, nm, q, sum = 0, ntitle = 0, nloc = 0, last = 0, ours;
                VF(p + 0x30 > o + stl || LS_MEMCMP(db + p, "mhit", 4), "track header", p);
                thl = g32(db + p + 4); ttl = g32(db + p + 8); nm = g32(db + p + 12);
                VF(thl < 0x30 || ttl < thl || ttl > o + stl - p, "track length", p);
                ids[k] = sids[k] = g32(db + p + 16);
                VF(!ids[k], "track id 0", p);
                VF(k && ids[k] <= ids[k - 1], "track ids not ascending", p);
                dbids[k] = thl >= 0x78 ? g64(db + p + 0x70) : 0;
                for (q = p + thl; sum < nm; sum++) {
                    uint32_t ml, mt;
                    VF(q + 40 > p + ttl || LS_MEMCMP(db + q, "mhod", 4), "string record header", q);
                    ml = g32(db + q + 8); mt = g32(db + q + 12);
                    VF(ml < 24 || ml > p + ttl - q, "string record length", q);
                    if (mt == 1 || mt == 2 || mt == 3 || mt == 4 || mt == 5 || mt == 6 || mt == 8 || mt == 12 ||
                        mt == 19 || mt == 20 || mt == 22)
                        VF(ml < 40 || 40 + g32(db + q + 28) > ml, "string length", q);
                    if (mt == 1) ntitle++;
                    if (mt == 2) nloc++;
                    last = mt;
                    q += ml;
                }
                ours = is_ours(db + p, db + p + thl, ttl - thl);
                if (ours) {
                    VF(q != p + ttl, "string records don't fill the entry", p);
                    VF(ntitle != 1, "title records", p);
                    VF(nloc != 1, "location records", p);
                    if (last != 2 || (marker && thl >= LS_MARK + 16 &&
                        (LS_MEMCMP(db + p + LS_MARK, "RFS1", 4) || g16(db + p + LS_MARK + 4) != LS_VER))) {
                        legacy++;
                        VF(legacy > legacy_ok, last != 2 ? "location not last" : "entry marker", p);
                    }
                    VF(thl < 0x124, "FLAC entry header short", p);
                    if (na) {
                        uint32_t lo = 0, hi = na, aid = g32(db + p + 0x120);
                        while (lo < hi) { uint32_t m = (lo + hi) / 2; if (sorted_a[m] < aid) lo = m + 1; else hi = m; }
                        VF(lo >= na || sorted_a[lo] != aid, "album id not in the album list", p);
                    } else {
                        VF(1, "FLAC entry without an album list", p);
                    }
                }
                if (na && thl >= 0x124) {
                    uint32_t aid = g32(db + p + 0x120);
                    for (uint32_t a = 0; a < na; a++) if (aids[a] == aid) { aref[a] = 1; break; }
                }
                p += ttl;
            }
            nt = n;
            ls_qsort(sids, nt, 4, u32cmp);
            for (uint32_t k = 1; k < nt; k++) VF(sids[k] == sids[k - 1], "duplicate track id", b);
            ls_qsort(dbids, nt, 8, u64cmp);
            for (uint32_t k = 1; k < nt; k++) VF(dbids[k] && dbids[k] == dbids[k - 1], "duplicate dbid", b);
        }
        o += stl;
    }
    VF(!ids, "no track list", 0);
    for (uint32_t a = 0; a < na; a++) VF(!aref[a], "album entry no track uses", a);
    /* pass 3: the playlists */
    for (o = hl; o < len; ) {
        uint32_t shl = g32(db + o + 4), stl = g32(db + o + 8), type = g32(db + o + 12);
        if (type == 2 || type == 3) {
            uint32_t b = o + shl, p, n, nmaster = 0, nours = 0, nitems = 0, *iids, ni = 0;
            VF(stl - shl < 12 || LS_MEMCMP(db + b, "mhlp", 4), "playlist list header", b);
            p = b + g32(db + b + 4); n = g32(db + b + 8);
            for (uint32_t k = 0, q = p; k < n; k++) {         /* items in this section, for the id table */
                uint32_t ptl;
                VF(q + 24 > o + stl || LS_MEMCMP(db + q, "mhyp", 4), "playlist header", q);
                ptl = g32(db + q + 8);
                VF(ptl < 24 || ptl > o + stl - q, "playlist length", q);
                nitems += g32(db + q + 16);
                q += ptl;
            }
            size_t section_start = v.u;
            iids = vmem(&v, (nitems + 1) * 4);
            VF(!iids, "out of memory", 0);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t phl = g32(db + p + 4), ptl = g32(db + p + 8), nmh = g32(db + p + 12), nit = g32(db + p + 16), q;
                int master = db[p + 20] == 1, sorts = 0;
                VF(phl < 0x24 || phl > ptl, "playlist header length", p);
                if (master) nmaster++;
                else if (ptl >= 0x28 && managed_playlist(g32(db + p + 0x20))) nours++;
                q = p + phl;
                for (uint32_t m = 0; m < nmh; m++) {
                    uint32_t ml, mt;
                    VF(q + 24 > p + ptl || LS_MEMCMP(db + q, "mhod", 4), "playlist record header", q);
                    ml = g32(db + q + 8); mt = g32(db + q + 12);
                    VF(ml < 24 || ml > p + ptl - q, "playlist record length", q);
                    if (master && mt == 52) {
                        uint32_t st = g32(db + q + 24), cnt = g32(db + q + 28), si;
                        uint8_t *seen;
                        VF(ml < 72 || cnt != nt || 72 + 4 * cnt > ml, "sort index size", q);
                        for (si = 0; si < 10 && SORTS[si] != st; si++);
                        VF(si == 10 || (sorts & (1 << si)), "sort index type", q);
                        sorts |= 1 << si;
                        seen = vmem(&v, nt + 1);
                        VF(!seen, "out of memory", 0);
                        LS_MEMSET(seen, 0, nt + 1);
                        for (uint32_t i = 0; i < cnt; i++) {
                            uint32_t ix = g32(db + q + 72 + 4 * i);
                            VF(ix >= nt || seen[ix], "sort index not a permutation", q);
                            seen[ix] = 1;
                        }
                        v.u -= (nt + 1 + 7) & ~(size_t)7;
                    } else if (master && mt == 53) {
                        uint32_t nj = g32(db + q + 28), at = 0;
                        VF(ml < 40 || 40 + 12 * nj > ml, "letter table size", q);
                        for (uint32_t i = 0; i < nj; i++) {
                            VF(g32(db + q + 40 + 12 * i + 4) != at, "letter table not contiguous", q);
                            at += g32(db + q + 40 + 12 * i + 8);
                        }
                        VF(nj ? at != nt : nt != 0, "letter table doesn't cover the tracks", q);
                    }
                    q += ml;
                }
                VF(master && sorts != 0x3ff, "master playlist sort indexes", p);
                VF(master && nit != nt, "master playlist item count", p);
                for (uint32_t i = 0; i < nit; i++) {
                    uint32_t il, ihl, iid, tid;
                    VF(q + 28 > p + ptl || LS_MEMCMP(db + q, "mhip", 4), "item header", q);
                    ihl = g32(db + q + 4); il = g32(db + q + 8);
                    VF(il < 28 || il > p + ptl - q || ihl < 28 || ihl > il, "item length", q);
                    iid = g32(db + q + 20); tid = g32(db + q + 24);
                    VF(!iid, "item id 0", q);
                    /* The type-100 record inside is not checked: it holds whatever iTunes left there. */
                    /* Podcast group headings in dataset 3 name a show, not an episode. */
                    int group = type == 3 && phl >= 0x2c && (g16(db + p + 0x2a) & 1) &&
                                (g16(db + q + 0x10) & 0x100) && !tid;
                    if (master) VF(tid != ids[i], "master item out of step with the track list", q);
                    else if (!group) VF(!in_sorted(sids, nt, tid), "item for a track that doesn't exist", q);
                    iids[ni++] = iid;
                    q += il;
                }
                VF(q != p + ptl, "playlist records don't fill it", p);
                p += ptl;
            }
            VF(nmaster != 1, "master playlists", b);
            VF(npl >= 0 && (int)nours != npl, "our playlist count", b);
            ls_qsort(iids, ni, 4, u32cmp);
            for (uint32_t i = 1; i < ni; i++) VF(iids[i] == iids[i - 1], "duplicate item id", b);
            v.u = section_start;
        }
        o += stl;
    }
    (void)nsec;
    return 0;
}
#undef VF


static int trk_id_cmp(const void *a, const void *b)
{
    uint32_t x = ((const struct trk *)a)->id, y = ((const struct trk *)b)->id;
    return (x > y) - (x < y);
}
struct aid_map { uint32_t id; int idx; };
static int aid_map_cmp(const void *a, const void *b)
{
    const struct aid_map *x = a, *y = b;
    if (x->id != y->id) return x->id < y->id ? -1 : 1;
    return (x->idx > y->idx) - (x->idx < y->idx);
}
static int emit_db_body(uint32_t *ix, const uint8_t *al_used)
{
    uint32_t mhbd_hl = g32(DB + 4);
    ON = 0; FIX_I = 0;
    if (o_mode == O_MEASURE) {
        oput(NULL, mhbd_hl);
    } else {
        uint8_t mh0[0x6c];
        LS_MEMCPY(mh0, DB, 0x6c);
        p16(mh0 + 0x30, 1);
        if (o_mode == O_WRITE && !g_unsigned_db)
            LS_MEMCPY(mh0 + 0x58, o_hash, 20);
        else
            LS_MEMSET(mh0 + 0x58, 0, 20);
        oput(mh0, 0x6c);
        if (mhbd_hl >= 0xa0) {
            /* Classic uses HASH58. An optional HASH72 covers the old image only. */
            copy_db(0x6c, 6);
            oput(NULL, 46);
            copy_db(0xa0, mhbd_hl - 0xa0);
        } else if (mhbd_hl > 0x6c) {
            copy_db(0x6c, mhbd_hl - 0x6c);
        }
    }
    for (int s = 0; s < NS; s++) {
        uint32_t start = ON;
        copy_db(S[s].offset, S[s].hl);
        if (S[s].type == 1) {
            oput("mhlt", 4); oput32(92); oput32(NT); oput(NULL, 80);
            for (int t = 0; t < NT; t++) {
                if (o_mode == O_MEASURE) {
                    oput(NULL, T[t].hl + T[t].ml);
                } else {
                    const struct trk *track = &T[t];
                    const struct imported *info = track->info;
                    uint32_t bytes = track->hl + track->ml;
                    uint32_t n = info ? LS_MARK + 16 : track->counts ? 0xb4 : 0;
                    if (n) {
                        uint8_t prefix[LS_MARK + 16];
                        if (track->h) LS_MEMCPY(prefix, track->h, n);
                        else if (db_copy(track->offset, prefix, n) < 0) return -1;
                        if (track->counts) apply_counts(prefix, track->counts);
                        if (info) {
                            p16(prefix + LS_MARK + 6, info->flags);
                            p32(prefix + LS_MARK + 12, info->stamp);
                            if (info->art_changed) {
                                p32(prefix + 0x160, info->art);
                                p16(prefix + 0x7c, info->art ? 1 : 0);
                                p32(prefix + 0x80, info->art_size);
                                prefix[0xa4] = info->art ? 1 : 2;
                            }
                        }
                        oput(prefix, n);
                    }
                    if (track->h) oput(track->h + n, bytes - n);
                    else copy_db(track->offset + n, bytes - n);
                }
            }
        } else if (S[s].type == 4) {
            uint32_t lstart = ON, n = 0;
            copy_db(S[s].body, S[s].list);
            for (int a = 0; a < NAL; a++) {
                if (al_used[a]) {
                    put_album(&AL[a]);
                    n++;
                }
            }
            ofix32(lstart + 8, n);
        } else if (S[s].type == 2 || S[s].type == 3) {
            uint32_t pos = S[s].body + S[s].list, kept = 0, lstart = ON;
            struct playlist master = {0};
            next_item = item_base;
            copy_db(S[s].body, S[s].list);
            for (uint32_t i = 0; i < S[s].count; i++) {
                struct playlist pl;
                if (read_playlist(&pl, pos, S[s].body + S[s].bl) < 0)
                    return -1;
                pos += pl.len;
                if (pl.header[20] == 1) {
                    if (put_master(&pl, ix) < 0)
                        return -1;
                    master = pl;
                } else if (managed_playlist(g32(pl.header + 32))) {
                    uint64_t id = g64(pl.header + 28);
                    int j = 0;
                    while (j < NPL && !(PL[j].deferred && PL[j].id == id)) j++;
                    if (j == NPL) continue;
                    if (put_deferred_playlist(&pl) < 0) return -1;
                } else if (put_desktop_playlist(&pl) < 0)
                    return -1;
                kept++;
            }
            if (master.len) {
                for (int i = 0; i < NPL; i++) {
                    if (PL[i].deferred) continue;
                    if (put_playlist(&master, &PL[i]) < 0)
                        return -1;
                    kept++;
                }
            }
            ofix32(lstart + 8, kept);
        } else {
            copy_db(S[s].body, S[s].bl);
        }
        ofix32(start + 8, ON - start);
        if (OERR) return -1;
    }
    if (ALS < 0 && NAL > 0) {
        uint32_t start = ON, lstart, n = 0;
        oput("mhsd", 4); oput32(0x60); oput32(0); oput32(4); oput(NULL, 0x60 - 16);
        lstart = ON;
        oput("mhla", 4); oput32(0x5c); oput32(0); oput(NULL, 0x5c - 12);
        for (int a = 0; a < NAL; a++) {
            if (al_used[a]) {
                put_album(&AL[a]);
                n++;
            }
        }
        ofix32(lstart + 8, n);
        ofix32(start + 8, ON - start);
        ofix32(20, (uint32_t)(NS + 1));
    }
    ofix32(8, ON);
    return OERR ? -1 : 0;
}

/* A positive result requests one buffered retry before reporting a mismatch. */
static int verify_stream(const char *path, uint32_t expected_len, const uint8_t *fwid,
                         uint8_t *image, uint32_t chunk)
{
    if (flush_for_readback())
        return fail("verify: flush failed");
    int fd = ls_open_r(path);
    uint32_t pos = 0, hl = 0, o;
    uint8_t file_hash[20];
    struct h58_ctx vh;
    if (fd < 0) return fail("verify: can't reopen new iTunesDB");
    if (ls_fsize(fd) != (long)expected_len) {
        ls_close(fd);
        return fail("verify: file size mismatch");
    }
    h58_init(&vh, OP->fwid);
    while (pos < expected_len) {
        uint32_t want = expected_len - pos;
        if (want > chunk)
            want = chunk;
        long got = ls_read(fd, o_wbuf, (long)want);
        if (got <= 0) { ls_close(fd); return fail("verify: short read"); }
        if (pos == 0) {
            if (got < 0x6c || LS_MEMCMP(o_wbuf, "mhbd", 4)) {
                ls_close(fd);
                return fail("verify: no mhbd header");
            }
            hl = g32(o_wbuf + 4);
            if (hl < 0x6c || hl > expected_len || g32(o_wbuf + 8) != expected_len || g16(o_wbuf + 0x30) != 1) {
                ls_close(fd);
                return fail("verify: header length");
            }
            LS_MEMCPY(file_hash, o_wbuf + 0x58, 20);
        }
        h58_upd(&vh, pos, o_wbuf, (uint32_t)got);
        if (image)
            LS_MEMCPY(image + pos, o_wbuf, (size_t)got);
        pos += (uint32_t)got;
    }
    uint8_t calc[20];
    h58_fin(&vh, calc);
    if (LS_MEMCMP(calc, o_hash, 20)) {
        ls_close(fd);
        /* Reopen from the start using buffered sub-sector reads once. */
        if (chunk > RETRY_BYTES)
            return 1;
        return fail("verify: data mismatch");
    }
    if (fwid) {
        if (LS_MEMCMP(calc, file_hash, 20)) { ls_close(fd); return fail("verify: signature"); }
    } else if (!is_zero20(file_hash)) {
        ls_close(fd);
        return fail("verify: unsigned hash non-zero");
    }
    o = hl;
    while (o < expected_len) {
        uint8_t sh[16];
        uint32_t shl, stl;
        if (ls_seek(fd, (long)o) != (long)o || ls_read(fd, sh, 16) != 16 || LS_MEMCMP(sh, "mhsd", 4)) {
            ls_close(fd);
            return fail("verify: section header");
        }
        shl = g32(sh + 4); stl = g32(sh + 8);
        if (shl < 16 || stl < shl || stl > expected_len - o) {
            ls_close(fd);
            return fail("verify: section length");
        }
        o += stl;
    }
    ls_close(fd);
    if (o != expected_len) return fail("verify: sections don't cover the file");
    return 0;
}

static int build_db(const char *out_path)
{
    uint32_t *ix, total_len;
    uint8_t *al_used;
    size_t tsave = t_used, vsz, avail;

    TNEW(KY, (NT + 1) * sizeof *KY);
    TNEW(ix, (NT + 1) * sizeof *ix);
    uint32_t max_items;
    if (playlist_limits(&max_items) < 0)
        return -1;
    TNEW(MP, (max_items + 1) * sizeof *MP);
    /* Up to four patches per playlist in each of the two playlist sections. */
    fix_capacity = 1024 + 8 * (uint32_t)NPL;
    TNEW(FIX, fix_capacity * sizeof *FIX);
    TNEW(al_used, (NAL + 1) * sizeof *al_used);
    LS_MEMSET(al_used, 0, (size_t)(NAL + 1));

    if (NAL > 0) {
        size_t tmap = t_used;
        struct aid_map *am;
        TNEW(am, (NAL + 1) * sizeof *am);
        for (int a = 0; a < NAL; a++) { am[a].id = AL[a].id; am[a].idx = a; }
        ls_qsort(am, (size_t)NAL, sizeof *am, aid_map_cmp);
        for (int t = 0; t < NT; t++) {
            uint32_t aid = T[t].album;
            int lo = 0, hi = NAL;
            while (lo < hi) {
                int mid = (lo + hi) / 2;
                if (am[mid].id < aid) lo = mid + 1; else hi = mid;
            }
            while (lo < NAL && am[lo].id == aid) { al_used[am[lo].idx] = 1; lo++; }
        }
        t_used = tmap;
    }

    for (int t = 0; t < NT; t++) {
        static const uint32_t types[6] = { 1, 3, 4, 5, 12, 22 };
        const uint8_t *h = T[t].h;
        if (h) {
            for (int j = 0; j < 6; j++)
                mhod_find(T[t].m, T[t].ml, types[j], &KY[t].s[j], &KY[t].n[j]);
        } else {
            h = db_at(T[t].offset, 0x60);
            if (!h)
                return -1;
        }
        KY[t].cd = g32(h + 0x5c);
        KY[t].tn = g32(h + 0x2c);
        if (!T[t].h && disk_strings(T[t].offset + T[t].hl, T[t].ml, types, 6, KY[t].s,
                                    KY[t].n, 1, t ? &KY[t - 1] : NULL) < 0)
            return -1;
    }

    /* Pass 1: measure total size and collect section/playlist length fixups. */
    o_mode = O_MEASURE; NFIX = 0; OERR = 0; o_nj_have = 0;
    if (emit_db_body(ix, al_used) < 0) {
        t_used = tsave;
        return OERR ? fail("too many playlists/sections") : -1;
    }
    total_len = ON;
    if (total_len > MAX_DB_SIZE)
        return fail("new iTunesDB too large");
    ls_qsort(FIX, NFIX, sizeof *FIX, fixup_cmp);

    /* Pass 2: hash unsigned images too so verification covers all track data. */
    LS_MEMSET(o_hash, 0, sizeof o_hash);
    stage = "hash database";
    o_mode = O_HASH;
    OERR = 0;
    h58_init(&o_h58, OP->fwid);
    if (emit_db_body(ix, al_used) < 0 || ON != total_len) {
        t_used = tsave;
        return fail("error hashing iTunesDB");
    }
    h58_fin(&o_h58, o_hash);

    if (!out_path) {
        R->verified = 1;
        t_used = tsave;
        return 0;
    }

    /* Pass 3: stream the database through a 4-64 KiB buffer. */
    avail = m_size - m_used - t_used;
    o_wcap = avail >= 65536u ? 65536u : (avail >= 16384u ? 16384u : 4096u);
    TNEW(o_wbuf, o_wcap + ALIGNMENT - 1);
    o_wbuf = aligned_buffer(o_wbuf);
    stage = "write database";
    o_wfd = ls_open_w(out_path);
    if (o_wfd < 0) { t_used = tsave; return fail("can't create new iTunesDB"); }
    o_mode = O_WRITE; o_wused = 0; OERR = 0;
    if (emit_db_body(ix, al_used) < 0) {
        ls_close(o_wfd);
        ls_remove(out_path);
        t_used = tsave;
        return fail("can't write new iTunesDB");
    }
    ow_flush();
    if (ls_close(o_wfd) < 0 || OERR || ON != total_len) {
        ls_remove(out_path);
        t_used = tsave;
        return fail("can't write new iTunesDB");
    }

    /* When the full schema check fits, reuse the bytes verified by hash58. */
    uint8_t *img = NULL, *vscratch = NULL;
    vsz = 64 * 1024 + 48 * (size_t)(NT + NAL + 1);
    for (int i = 0; i < NPL; i++) vsz += 4 * (size_t)PL[i].ntix;
    avail = m_size - m_used - t_used;
    if ((size_t)total_len + vsz + ALIGNMENT + 64 <= avail) {
        TNEW(img, total_len);
        TNEW(vscratch, vsz);
    }
    const uint8_t *fwid = g_unsigned_db ? NULL : OP->fwid;
    uint32_t chunk = o_wcap < WINDOW ? o_wcap : WINDOW;
    stage = "verify database";
    int status = verify_stream(out_path, total_len, fwid, img, chunk);
    if (status > 0) {
        ls_diagnostic("retry database verification");
        status = verify_stream(out_path, total_len, fwid, img, RETRY_BYTES);
    }
    if (status ||
        (img && ls_verify(img, total_len, fwid, tmpl_hl >= LS_MARK + 16, R->skipped,
                          R->playlists, vscratch, vsz, R->msg, sizeof R->msg) < 0)) {
        t_used = tsave;
        return -1;
    }

    R->verified = 1;
    t_used = tsave;
    return 0;
}

/* rv_format returns the length written, so check the full path before copying. */
int ls_path(char *out, size_t capacity, const char *base, const char *suffix)
{
    size_t n = LS_STRLEN(base), m = LS_STRLEN(suffix);
    if (n >= capacity || m >= capacity - n) return 0;
    LS_MEMCPY(out, base, n);
    LS_MEMCPY(out + n, suffix, m + 1);
    return 1;
}

static char dbp[PATHMAX], tmp[PATHMAX], bak[PATHMAX], pcp[PATHMAX], pending[PATHMAX];

/* Keep the empty Classic library entirely in the reader window. Only the
 * verified import is ever installed, even on the first sync. */
static void empty_library(void)
{
    static const struct { uint8_t type; char tag[5]; } lists[] = {
        {1, "mhlt"}, {4, "mhla"}, {3, "mhlp"}, {2, "mhlp"}
    };
    const unsigned count = sizeof lists / sizeof lists[0];
    uint8_t *db = source.data, *p = db + 244, master_id[8];
    LS_MEMSET(db, 0, WINDOW);
    LS_MEMCPY(db, "mhbd", 4);
    p32(db + 4, 244);
    p32(db + 16, 0x30);
    p32(db + 20, count);
    rnd8(db + 0x18);
    rnd8(db + 0x24);
    rnd8(db + 0x48);
    rnd8(master_id);
    for (unsigned i = 0; i < count; i++) {
        unsigned type = lists[i].type;
        uint8_t *section = p;
        uint8_t *list = section + 96;
        LS_MEMCPY(section, "mhsd", 4);
        p32(section + 4, 96);
        p32(section + 12, type);
        LS_MEMCPY(list, lists[i].tag, 4);
        p32(list + 4, 92);
        p = list + 92;
        if (type == 2 || type == 3) {
            p32(list + 8, 1);
            uint8_t *pl = p;
            LS_MEMCPY(pl, "mhyp", 4);
            p32(pl + 4, 108);
            p32(pl + 12, 1);
            pl[20] = 1;
            p32(pl + 24, mac_time(OP->now));
            LS_MEMCPY(pl + 28, master_id, 8);
            p16(pl + 40, 1);
            p32(pl + 44, 1);
            LS_MEMCPY(pl + 0x3c, db + 0x24, 8);
            LS_MEMCPY(pl + 0x44, master_id, 8);
            p = put_mhod(pl + 108, 1, (const uint8_t *)"iPod", 4, 0);
            p32(pl + 8, p - pl);
        }
        p32(section + 8, p - section);
    }
    source.size = source.valid = p - db;
    p32(db + 8, source.size);
}

/* Play Counts is indexed by the old track order. Stage it only while
 * iTunesDB is absent, so the active DB tells recovery which order won. */
static int restore_library(void)
{
    int fd = ls_open_known(dbp);
    if (fd < 0 && fd != LS_MISSING) {
        ls_diagnostic("open %s code=%d", dbp, fd);
        return -1;
    }
    if (fd == LS_MISSING) {
        int backup = ls_open_known(bak);
        if (backup == LS_MISSING) {
            if (missing_file(pending) && missing_file(pcp)) return LS_MISSING;
            ls_diagnostic("missing iTunesDB and backup, Play Counts or pending counts present or unreadable");
            return -1;
        }
        ls_diagnostic("restore %s open=%d", bak, backup);
        if (backup < 0 || ls_close(backup) < 0) return -1;
    }
    int staged = ls_open_known(pending);
    if (staged != LS_MISSING) ls_diagnostic("recover %s open=%d", pending, staged);
    if (staged >= 0) {
        ls_close(staged);
        if (fd >= 0) {
            if (ls_remove(pending) < 0) { ls_close(fd); return -1; }
        } else {
            int existing = ls_open_known(pcp);
            if (existing >= 0) ls_close(existing);
            if (existing != LS_MISSING || ls_rename(pending, pcp) < 0) return -1;
        }
    } else if (staged != LS_MISSING) {
        if (fd >= 0) ls_close(fd);
        return -1;
    }
    if (fd == LS_MISSING) {
        if (ls_rename(bak, dbp) < 0) return -1;
        fd = ls_open_r(dbp);
        if (fd < 0) return -1;
    }
    return fd;
}

static int sync_library(const struct ls_opts *o, void *mem, size_t memsz,
                        struct ls_result *r)
{
    int fd, i, old_audio = 0, nours_old = 0, todo = 0, unordered = 0;
    void *tv;
    uint32_t next_id = 0;
    size_t tsave_scan, tsave_tag, avail;

    LS_MEMSET(r, 0, sizeof *r);
    R = r; OP = o;
    m_base = mem; m_used = 0; m_size = memsz & ~(size_t)7;
    LS_MEMCPY(r_seed, o->seed, 8); r_ctr = 0;
    NPL = NT = NOT = NAL = NF = DET = 0; AL = 0; OT = 0; FC0 = FCL = 0; t_used = 0; ON = 0;
    covers = NULL;
    LS_MEMSET(pictures, 0, sizeof pictures);
    DE = 0; tagbuf = 0; tagbuf_cap = 0;

    if (!mem || !m_size) {
        failed_request = 3u << 20;
        return no_memory();
    }
    if (!ls_path(dbp, sizeof dbp, o->root, "/iPod_Control/iTunes/iTunesDB") ||
        !ls_path(row_path, sizeof row_path, dbp, ".rfs-rows") ||
        !ls_path(tmp, sizeof tmp, dbp, ".rfs-new") ||
        !ls_path(bak, sizeof bak, dbp, ".rfs-old") ||
        !ls_path(pcp, sizeof pcp, o->root, "/iPod_Control/iTunes/Play Counts") ||
        !ls_path(pending, sizeof pending, pcp, ".rfs-pending"))
        return fail("library path too long");
    stage = "open library";
    fd = restore_library();
    int fresh = fd == LS_MISSING;
    if (fd < 0 && !fresh) return fail("cannot open library");
    ls_remove(tmp);
    ls_remove(row_path);
    source.fd = fd;
    uint8_t *cache;
    NEW(cache, WINDOW + ALIGNMENT - 1);
    source.data = aligned_buffer(cache);
    if (fresh) {
        empty_library();
    } else {
        long n = ls_fsize(fd);
        if (n < 0x100 || (unsigned long)n > MAX_DB_SIZE)
            return fail("iTunesDB size bad");
        source.size = r->db_bytes = n;
    }
    stage = "read database";
    if (parse_db() < 0) return -1;
    for (i = 0; i < NOT; i++) {
        if (OT[i].id > next_id)
            next_id = OT[i].id;
        if (OT[i].ours && OT[i].info->type != M4V_TYPE) old_audio++;
        if (OT[i].ours) nours_old++;
    }
    if (!fresh) r_ctr = next_id;

    stage = "scan folders";
    playlists_only = pl_changed = music_missing = partial_music = partial_lists = unread_music = 0;
    unreadable = NULL;
    PL = NULL;
    pl_cap = 0;
    tsave_scan = t_used;
    TNEW(DE, MAXDE * sizeof *DE);
    ls_status(LS_SCANNING_MUSIC);
    LS_SNPRINTF(g_path, sizeof g_path, "%s/Music", o->root);
    if ((tv = ls_opendir(g_path))) {
        ls_closedir(tv);
        LS_SNPRINTF(g_rel, sizeof g_rel, "/Music");
        g_video = 0;
        if (scan(6, 0) < 0) return -1;
    } else {
        dir_failure("/Music");
        music_missing = 1;
        if (old_audio > 0) return fail("can't open /Music");
    }
    r->audio = NF;
    /* A missing root could be a directory I/O failure. */
    LS_SNPRINTF(g_path, sizeof g_path, "%s/TV Shows", o->root);
    if ((tv = ls_opendir(g_path))) {
        ls_closedir(tv);
        ls_status(LS_SCANNING_SHOWS);
        LS_SNPRINTF(g_rel, sizeof g_rel, "/TV Shows");
        g_video = 1;
        if (scan(9, 0) < 0) return -1;
        g_video = 0;
    } else if (nours_old > old_audio) {
        dir_failure("/TV Shows");
        return fail("cannot open /TV Shows");
    }
    r->videos = NF - r->audio;
    LS_SNPRINTF(g_path, sizeof g_path, "%s/Playlists", o->root);
    tv = ls_opendir(g_path);
    pl_missing = !tv;
    if (tv) {
        ls_closedir(tv);
        playlists_only = 1;
        LS_SNPRINTF(g_rel, sizeof g_rel, "/Playlists");
        if (scan(10, 0) < 0) return -1;
    }
    if (NPL) ls_qsort(PL, NPL, sizeof *PL, plf_cmp);
    t_used = tsave_scan;
    DE = 0;

    if (compact_files() < 0) return -1;
    if (!r->audio && old_audio && !partial_music) {
        /* An empty or missing /Music is more likely a read failure than an intent to drop the library. */
        r->error = LS_NO_MUSIC;
        LS_SNPRINTF(r->msg, sizeof r->msg, "no music found, keeping %d tracks", old_audio);
        return -1;
    }
    stage = "match playlists";
    if (pl_check() < 0) return -1;
    r->playlists = NPL;
    if (!NF && !nours_old && !pl_changed) {
        r->tracks = NOT;
        return 0;
    }

    {
        stage = "match tracks";
        if (match_files() < 0 || retain_unreadable() < 0) return -1;
        if (!r->audio && old_audio) {
            for (i = 0; i < NOT; i++)
                if (OT[i].ours && OT[i].info->type != M4V_TYPE && !OT[i].deferred)
                    return fail("incomplete directory scan");
        }
        drop_files();
    }

    ls_status(LS_CHECKING_MOVES);
    tsave_tag = t_used;
    avail = m_size - m_used - t_used;
    if (avail >= (size_t)TAGLIM + (256u << 10)) tagbuf_cap = TAGLIM;
    else if (avail >= (256u << 10) + (64u << 10)) tagbuf_cap = 256u << 10;
    else tagbuf_cap = 64u << 10;
    TNEW(tagbuf, tagbuf_cap);

    {
        stage = "check moves";
        if (match_renames() < 0) return -1;
        drop_files();
        /* A track missing elsewhere may have moved into a folder that was not read. */
        for (i = 0; unread_music && i < NOT; i++)
            if (OT[i].ours && !OT[i].used) {
                ls_diagnostic("keep missing track %u, a folder was not read", (unsigned)OT[i].id);
                keep_missing(&OT[i]);
            }
        for (int f = 0; f < NF; f++) {
            const struct trk *t = F[f].old >= 0 ? &OT[F[f].old] : NULL;
            size_t check = t_used;
            if (F[f].renamed && !missing_track(t, F[f].path)) return fail("incomplete directory scan");
            t_used = check;
            if (!t || F[f].renamed) todo++;
            else if (t->info->bytes != F[f].size || t->info->mtime != mac_time(F[f].mtime)) todo++;
            else if (t->info->rebuild) todo++;
            else if (needs_art(&F[f], t)) todo++;
        }
        for (i = 0; i < NOT; i++) {
            if (!OT[i].ours || OT[i].used) continue;
            size_t check = t_used;
            if (!missing_track(&OT[i], NULL)) return fail("incomplete directory scan");
            t_used = check;
            r->removed++;
        }
        if (todo || r->removed || pl_changed)
            for (i = 1; i < NOT; i++)
                if (OT[i].id <= OT[i - 1].id) {
                    unordered = 1;
                    break;
                }
        if (!todo && !r->removed && !pl_changed && !unordered) {
            r->kept += NF;
            for (int j = 0; j < NF; j++)
                if (OT[F[j].old].info->flags & LS_F_NOALBUM) r->noalbum++;
            r->tracks = NOT;
            if (o->progress) o->progress(NF, NF);
            t_used = tsave_tag;
            return 0;
        }
    }

    /* Refuse to write over a signed database that belongs to another iPod.
     * Unsigned databases (all-zero hash58, e.g. QEMU SHA1_ZERO=1) keep zero hash58. */
    stage = "check signature";
    if (g16(DB + 0x30) > 1) return fail("unsupported database signature");
    g_unsigned_db = !fresh && is_zero20(DB + 0x58);
    if (!fresh && !g_unsigned_db) {
        uint8_t hs[20];
        struct h58_ctx hash;
        h58_init(&hash, o->fwid);
        for (uint32_t pos = 0; pos < source.size; pos += WINDOW) {
            uint32_t len = source.size - pos;
            if (stopped()) return stop_sync();
            if (len > WINDOW)
                len = WINDOW;
            const uint8_t *data = db_at(pos, len);
            if (!data)
                return -1;
            h58_upd(&hash, pos, data, len);
        }
        h58_fin(&hash, hs);
        if (LS_MEMCMP(hs, DB + 0x58, 20)) { r->error = LS_OTHER_IPOD; return fail("iTunesDB signature doesn't match this iPod"); }
    }
    if (tmpl_hl < LS_MARK + 16)
        return fail("iTunesDB track header too short");
    stage = fresh ? "create library" : "read Play Counts";
    if (fresh) {
        if (!ls_path(g_path, sizeof g_path, o->root, "/iPod_Control") ||
            !ls_ensure_directory(g_path) ||
            !ls_path(g_path, sizeof g_path, o->root, "/iPod_Control/iTunes") ||
            !ls_ensure_directory(g_path))
            return fail("cannot create library folder");
    } else if ((r->playcounts = merge_playcounts(pcp)) < 0)
        return fail("invalid Play Counts");

    stage = "read albums";
    if (load_albums() < 0)
        return -1;
    stage = "parse tracks";
    if (o->progress) o->progress(0, NF);
    /* Reserve space for indexes as well as variable-length metadata. */
    stage_rows = (size_t)todo > (m_size - m_used - t_used) / 4096;
    ls_diagnostic("to_parse=%d staging=%s", todo, stage_rows ? "disk" : "memory");
    NEW(T, (NOT - nours_old + r->kept + NF + 1) * sizeof *T);
    for (i = 0; i < NOT; i++)
        if (!OT[i].ours || OT[i].deferred) T[NT++] = OT[i];
    for (int f = 0; f < NF; f++) {
        if (o->progress && !(f & 7)) o->progress(f, NF);
        struct trk *old = F[f].old >= 0 ? &OT[F[f].old] : NULL;
        int rc, same = old && !F[f].renamed && old->info->bytes == F[f].size && old->info->mtime == mac_time(F[f].mtime);
        if (same && !old->info->rebuild) {
            F[f].row = &T[NT];
            old->info->path = F[f].path;
            if (needs_art(&F[f], old)) {
                if (stopped()) return stop_sync();
                if (!recover_cover(&F[f])) artwork_failed(&F[f]);
            } else if (old->info->flags & LS_F_EMBEDDED) {
                F[f].cover = NULL;
            }
            T[NT++] = *old;
            r->kept++;
            if (old->info->flags & LS_F_NOALBUM) r->noalbum++;
            continue;
        }
        if (stopped()) return stop_sync();
        size_t saved = t_used;
        struct trk previous;
        if (old) {
            previous = *old;
            TNEW(previous.h, 0x164);
            if (db_copy(old->offset, previous.h, 0x164) < 0) return -1;
            if (old->counts) apply_counts(previous.h, old->counts);
        }
        skip_reason[0] = 0;
        rc = make_track(&F[f], old ? old->id : next_id + 1, old ? &previous : NULL);
        t_used = saved;
        if (rc < 0) {
            ls_diagnostic("failed track | %s", F[f].path);
            return -1;
        }
        if (!rc) {
            /* not readable now: an entry it already had stays as it was */
            r->skipped++;
            ls_diagnostic("skip%s %s | %s", old ? " (kept old entry)" : "",
                          skip_reason[0] ? skip_reason : "invalid or unreadable media header", F[f].path);
            if (old) { T[NT++] = *old; r->kept++; }
            continue;
        }
        F[f].row = &T[NT - 1];
        F[f].row->info->path = F[f].path;
        if (!old) { r->added++; next_id++; }
        else if (F[f].renamed) r->renamed++;
        else if (same) r->migrated++;
        else r->updated++;
    }
    t_used = tsave_tag;
    tagbuf = 0;

    if (old_audio && r->removed && r->skipped) {
        int audio = 0;
        for (int j = 0; j < NT; j++)
            if (T[j].ours && T[j].info->type != M4V_TYPE) audio++;
        if (!audio) return fail("no readable songs, keeping library");
    }
    stage = "verify temporary tracks";
    if (reopen_rows() < 0) return -1;
    if (o->progress) o->progress(NF, NF);
    r->tracks = NT;
    stage = "artwork";
    if (covers) {
        int pending = 0;
        for (int f = 0; f < NF; f++) {
            struct cover *c = F[f].cover;
            struct imported *row = F[f].row ? F[f].row->info : NULL;
            if (!c || !row) continue;
            uint32_t art = row->art;
            if (art && (row->flags & LS_F_TRACK_ART) && !c->offset && row->stamp == c->stamp) {
                c->id = art;
                c->size = row->art_size;
            } else if (c->path && !c->owner &&
                       (!(row->flags & LS_F_TRACK_ART) || c->offset || row->stamp != c->stamp)) {
                c->owner = F[f].row->dbid;
                pending++;
            }
        }
        if (pending) {
            ls_status(LS_PREPARING_ARTWORK);
            const char *error = write_covers(o, covers, m_base + m_used, m_size - m_used);
            if (error) r->art_error = error;
        }
        for (int f = 0; f < NF; f++) {
            struct cover *c = F[f].cover;
            struct imported *row = F[f].row ? F[f].row->info : NULL;
            if (!c || !row || (!c->id && r->art_error)) continue;
            uint16_t flags = row->flags;
            uint16_t checked = (flags | LS_F_ART_CHECKED | LS_F_TRACK_ART) & ~LS_F_EMBEDDED;
            if (c->offset && c->id) checked |= LS_F_EMBEDDED;
            if (c->id)
                checked &= ~LS_F_NO_COVER;
            else
                checked |= LS_F_NO_COVER;
            int changed = flags != checked || row->stamp != c->stamp;
            if (row->art != c->id) {
                row->art = c->id;
                row->art_size = c->id ? c->size : 0;
                row->art_changed = 1;
                changed = 1;
            }
            if (changed && F[f].old >= 0) r->migrated++;
            row->flags = checked;
            row->stamp = c->stamp;
        }
    }
    int tracks_changed = r->added || r->updated || r->renamed || r->migrated || r->removed || unordered;
    if (!tracks_changed && !pl_changed) return 0;
    if (unordered) r->reordered = 1;
    /* The track list is written in ascending id order, as iTunes and Finder write it. The sort
       indexes and playlist items are built from this order. */
    ls_qsort(T, NT, sizeof *T, trk_id_cmp);

    stage = "resolve playlists";
    if (pl_resolve() < 0) return -1;
    if (!tracks_changed && !pl_changed) return 0;
    stage = "build indexes";
    ls_status(LS_WRITING_LIBRARY);
    if (build_db(tmp) < 0) {
        ls_remove(tmp);
        return -1;
    }
    stage = "install database";
    if (fresh) {
        if (!missing_file(dbp) || !missing_file(bak)) {
            ls_remove(tmp);
            return fail("library changed during import");
        }
    } else {
        int close_result = ls_close(source.fd);
        source.fd = -1;
        if (close_result)
            return fail("cannot close library");
        /* A rename onto an existing file fails or doubles its entry. */
        if ((ls_remove(bak) < 0 && !missing_file(bak)) || ls_rename(dbp, bak) < 0) {
            ls_remove(tmp);
            return fail("cannot move the old iTunesDB");
        }
    }
    if (r->playcounts && ls_rename(pcp, pending) < 0) {
        ls_rename(bak, dbp);
        return fail("cannot stage Play Counts");
    }
    if (ls_rename(tmp, dbp) < 0) {
        if (fresh) ls_remove(tmp);
        else if (!r->playcounts || ls_rename(pending, pcp) == 0) ls_rename(bak, dbp);
        return fail("cannot install the new iTunesDB");
    }
    if (r->playcounts) ls_remove(pending);
    r->wrote = 1;
    return 0;
}

static int last_sync_idle(const char *root)
{
    if (!ls_path(g_rel, sizeof g_rel, root, IDLE_MARK)) return 0;
    int fd = ls_open_r(g_rel);
    if (fd < 0) return 0;
    ls_close(fd);
    return 1;
}

static void mark_idle(const char *root, int idle)
{
    static const char *const folders[] = {"/Reprise", "/Reprise/Data", "/Reprise/Data/Extensions",
                                          "/Reprise/Data/Extensions/folder-sync"};
    if (!idle) {
        if (ls_path(g_rel, sizeof g_rel, root, IDLE_MARK)) ls_remove(g_rel);
        return;
    }
    for (unsigned i = 0; i < sizeof folders / sizeof *folders; i++)
        if (!ls_path(g_rel, sizeof g_rel, root, folders[i]) || !ls_ensure_directory(g_rel)) return;
    if (!ls_path(g_rel, sizeof g_rel, root, IDLE_MARK)) return;
    int fd = ls_open_w(g_rel);
    if (fd >= 0) ls_close(fd);
}

int ls_sync(const struct ls_opts *o, void *mem, size_t memsz, struct ls_result *r)
{
    source = rows = (struct reader){.fd = -1};
    buffered = 0;
    peak = failed_request = 0;
    fat_names = o->filesystem && LS_STRLEN(o->filesystem) == 5 && !LS_MEMCMP(o->filesystem, "FAT32", 5);
    stage = "allocate arena";
    /* Syncs that change nothing share one file: they keep the last report. */
    int was_idle = last_sync_idle(o->root);
    if (!was_idle)
        ls_log_start();
    ls_diagnostic("Folder Sync filesystem=%s free_heap=%u arena=%u", o->filesystem ? o->filesystem : "host",
                  o->free_bytes, (unsigned)memsz);
    int result = sync_library(o, mem, memsz, r);
    if (source.fd >= 0)
        ls_close(source.fd);
    if (rows.fd >= 0) ls_close(rows.fd);
    if (rows.data) ls_remove(row_path);
    if (r->art_error) ls_diagnostic("artwork %s", r->art_error);
    if (result) ls_diagnostic("error stage=%s | %s", stage, r->msg);
    ls_diagnostic("folder_playlists=%d unmatched_entries=%d unmarked_absent=%d no_album=%d",
                  r->folder_playlists, r->unmatched, r->unmatched_desktop, r->noalbum);
    ls_diagnostic("arena_peak=%u failed_request=%u input_db=%u staged_bytes=%u",
                  (unsigned)peak, (unsigned)failed_request, r->db_bytes, rows.size);
    int idle = !result && !r->wrote && !r->skipped && !r->art_error && !r->deferred_playlists &&
                !r->unmatched && !r->unmatched_desktop;
    ls_diagnostic("result=%d wrote=%d verified=%d music=%d videos=%d tracks=%d playlists=%d deferred_playlists=%d kept=%d added=%d updated=%d moved=%d removed=%d skipped=%d idle=%d",
                  result, r->wrote, r->verified, r->audio, r->videos, r->tracks, r->playlists, r->deferred_playlists,
                  r->kept, r->added, r->updated, r->renamed, r->removed, r->skipped, idle);
    r->logged = ls_log_flush();
    if (idle != was_idle) mark_idle(o->root, idle);
    return result;
}
