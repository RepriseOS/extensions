/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

#include "../tables.h"
/* FAT short entries have no code page field. Use the DOS default only
 * for 8.3 names that are not already valid native UTF-8. */
static const uint16_t dos437[] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee,
    0x00ec, 0x00c4, 0x00c5, 0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9, 0x00ff, 0x00d6,
    0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192, 0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa,
    0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb, 0x2591, 0x2592, 0x2593, 0x2502,
    0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510, 0x2514,
    0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
    0x256c, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c,
    0x2588, 0x2584, 0x258c, 0x2590, 0x2580, 0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
    0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229, 0x2261, 0x00b1, 0x2265, 0x2264, 0x2320,
    0x2321, 0x00f7, 0x2248, 0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0,
};

/* Keep native short names intact for disk access. Decode only the library text. */
unsigned filename_next(const uint8_t *s, size_t n, uint32_t *cp)
{
    unsigned k = utf8_next(s, n, cp);

    if (ls_state.fat_names && *cp == 0xfffd && !(k == 3 && !memcmp(s, "\xef\xbf\xbd", 3))) {
        *cp = dos437[*s - 128];
        return 1;
    }
    return k;
}

/* UTF-8 to UTF-16LE, '/' to ':' if colon. out NULL only counts. Returns bytes. */
uint32_t u8to16(const uint8_t *s, int n, uint8_t *out, int colon)
{
    uint32_t w = 0, cp;

    while (n > 0) {
        int k = colon ? filename_next(s, n, &cp) : utf8_next(s, n, &cp);
        s += k;
        n -= k;
        if (colon && cp == '/') {
            cp = ':';
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            if (out != NULL) {
                write_le16(out + w, 0xd800 | cp >> 10);
                write_le16(out + w + 2, 0xdc00 | (cp & 0x3ff));
            }
            w += 4;
        } else {
            if (out != NULL) {
                write_le16(out + w, cp);
            }
            w += 2;
        }
    }

    return w;
}

/* str.lower(), str.upper() for the scripts that occur in tags. Full Unicode tables
 * are not needed for sorting. */
uint32_t lowercase(uint32_t c)
{
    if (c < 0x80) {
        return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    }
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) {
        return c + 32;
    }
    if (c >= 0x100 && c <= 0x17f) {
        if (c == 0x130) {
            return 'i';
        }
        if (c == 0x178) {
            return 0xff;
        }
        if (c == 0x138 || c == 0x149 || c == 0x17f) {
            return c;
        }
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) {
            return (c & 1) ? c + 1 : c;
        }
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3ab && c != 0x3a2) {
        return c + 32;
    }
    if (c == 0x386) {
        return 0x3ac;
    }
    if (c >= 0x388 && c <= 0x38a) {
        return c + 37;
    }
    if (c == 0x38c) {
        return 0x3cc;
    }
    if (c == 0x38e || c == 0x38f) {
        return c + 63;
    }
    if (c >= 0x400 && c <= 0x40f) {
        return c + 80;
    }
    if (c >= 0x410 && c <= 0x42f) {
        return c + 32;
    }
    if (c >= 0x1e00 && c <= 0x1eff && !(c >= 0x1e96 && c <= 0x1e9f)) {
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x2160 && c <= 0x216f) {
        return c + 16;
    }
    if (c >= 0xff21 && c <= 0xff3a) {
        return c + 32;
    }

    return c;
}

uint32_t uppercase(uint32_t c)
{
    if (c < 0x80) {
        return (c >= 'a' && c <= 'z') ? c - 32 : c;
    }
    if (c == 0xb5) {
        return 0x39c;
    }
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) {
        return c - 32;
    }
    if (c == 0xff) {
        return 0x178;
    }
    if (c >= 0x100 && c <= 0x17f) {
        if (c == 0x131) {
            return 'I';
        }
        if (c == 0x17f) {
            return 'S';
        }
        if (c == 0x138 || c == 0x149) {
            return c;
        }
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) {
            return (c & 1) ? c : c - 1;
        }
        return (c & 1) ? c - 1 : c;
    }
    if (c == 0x3c2) {
        return 0x3a3;
    }
    if (c >= 0x3b1 && c <= 0x3cb) {
        return c - 32;
    }
    if (c == 0x3ac) {
        return 0x386;
    }
    if (c >= 0x3ad && c <= 0x3af) {
        return c - 37;
    }
    if (c == 0x3cc) {
        return 0x38c;
    }
    if (c == 0x3cd || c == 0x3ce) {
        return c - 63;
    }
    if (c >= 0x430 && c <= 0x44f) {
        return c - 32;
    }
    if (c >= 0x450 && c <= 0x45f) {
        return c - 80;
    }
    if (c >= 0x1e00 && c <= 0x1eff && !(c >= 0x1e96 && c <= 0x1e9f)) {
        return (c & 1) ? c - 1 : c;
    }
    if (c >= 0x2170 && c <= 0x217f) {
        return c - 16;
    }
    if (c >= 0xff41 && c <= 0xff5a) {
        return c - 32;
    }

    return c;
}

int is_digit(uint32_t c)
{
    return (c >= '0' && c <= '9') || c == 0xb2 || c == 0xb3 || c == 0xb9 || (c >= 0x660 && c <= 0x669) ||
           (c >= 0xff10 && c <= 0xff19);
}

int is_alnum(uint32_t c)
{
    if (c < 0x80) {
        return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
    }
    if (c < 0x100) {
        return c == 0xaa || c == 0xb2 || c == 0xb3 || c == 0xb5 || c == 0xb9 || c == 0xba ||
               (c >= 0xbc && c <= 0xbe) || (c >= 0xc0 && c != 0xd7 && c != 0xf7);
    }

    return (c >= 0x100 && c <= 0x2af) ||
           (c >= 0x370 && c <= 0x3ff && c != 0x375 && c != 0x37e && c != 0x384 && c != 0x385 && c != 0x387 &&
            c != 0x3f6) ||
           (c >= 0x400 && c <= 0x52f && !(c >= 0x482 && c <= 0x489)) || (c >= 0x5d0 && c <= 0x5ea) ||
           (c >= 0x620 && c <= 0x64a) || (c >= 0x660 && c <= 0x669) || (c >= 0x1e00 && c <= 0x1fbc) ||
           (c >= 0x2160 && c <= 0x2188) || (c >= 0x3041 && c <= 0x3096) || (c >= 0x30a1 && c <= 0x30fa) ||
           (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x4e00 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7a3) ||
           (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff10 && c <= 0xff19) || (c >= 0xff21 && c <= 0xff3a) ||
           (c >= 0xff41 && c <= 0xff5a) || (c >= 0xff66 && c <= 0xff9d);
}

/* Composes base + combining mark (NFC), so a name stored decomposed matches its precomposed form. */
uint32_t nfc_pair(uint32_t b, uint32_t m)
{
    int lo = 0, hi = (int)(sizeof(nfc_tab) / sizeof(nfc_tab[0])) - 1;
    uint32_t key = b << 16 | m;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t k = (uint32_t)nfc_tab[mid][0] << 16 | nfc_tab[mid][1];

        if (k == key) {
            return nfc_tab[mid][2];
        }
        if (k < key) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }

    return 0;
}

int key_is(const uint8_t *k, int kn, const char *name)
{
    int i;

    for (i = 0; i < kn && name[i]; ++i) {
        uint8_t c = k[i];

        if (c >= 'a' && c <= 'z') {
            c -= 32;
        }
        if (c != (uint8_t)name[i]) {
            return 0;
        }
    }

    return i == kn && !name[i];
}

/* As flacsync.py num(): digits of the part-th '/'-separated field, blanks trimmed. */
uint32_t tag_num(const uint8_t *s, int n, int part)
{
    int a = 0, b, i;
    uint32_t v = 0;

    while (part--) { /* skip one '/' */
        while (a < n && s[a] != '/') {
            ++a;
        }
        if (a >= n) {
            return 0;
        }

        ++a;
    }

    for (b = a; b < n && s[b] != '/'; ++b)
        ;

    while (a < b && (s[a] == ' ' || (s[a] >= 9 && s[a] <= 13))) {
        ++a;
    }
    if (a + 1 < b && s[a] == 0xc2 && s[a + 1] == 0xa0) {
        a += 2;
    }

    while (b > a && (s[b - 1] == ' ' || (s[b - 1] >= 9 && s[b - 1] <= 13))) {
        --b;
    }
    if (b - 1 > a && s[b - 2] == 0xc2 && s[b - 1] == 0xa0) {
        b -= 2;
    }
    if (a == b) {
        return 0;
    }

    for (i = a; i < b; ++i) {
        if (s[i] < '0' || s[i] > '9') {
            return 0;
        }

        v = v * 10 + (s[i] - '0');
    }
    return v;
}

/* Byte length of the first `chars` UTF-8 characters (DATE[:4]). */
int first_chars(const uint8_t *s, int n, int chars)
{
    int i = 0;

    while (i < n && chars--) {
        uint32_t cp;
        i += utf8_next(s + i, n - i, &cp);
    }
    return i;
}

int has_ext(const char *n, const char *ext)
{
    size_t l = strlen(n), e = strlen(ext);

    if (l <= e || (n[0] == '.' && n[1] == '_')) {
        return 0;
    }

    for (size_t i = 0; i < e; ++i) {
        char c = n[l - e + i];

        if (c >= 'A' && c <= 'Z') {
            c += 32;
        }
        if (c != ext[i]) {
            return 0;
        }
    }

    return 1;
}
