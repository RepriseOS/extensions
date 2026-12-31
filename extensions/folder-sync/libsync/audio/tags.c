/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static uint32_t at_pool_used;

void at_pool_reset(void)
{
    at_pool_used = 0;
}

static uint8_t *at_pool_alloc(uint32_t n)
{
    uint8_t *p;

    if (n > AT_POOL_CAP - at_pool_used) {
        return NULL;
    }

    p = ls_state.tagbuf + AT_POOL_BASE + at_pool_used;
    at_pool_used += n;
    return p;
}

uint16_t at_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

uint32_t at_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

uint64_t at_be64(const uint8_t *p)
{
    return ((uint64_t)at_be32(p) << 32) | at_be32(p + 4);
}

uint32_t at_syncsafe(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7fu) << 21) | ((uint32_t)(p[1] & 0x7fu) << 14) |
           ((uint32_t)(p[2] & 0x7fu) << 7) | (uint32_t)(p[3] & 0x7fu);
}

void at_set_utf8(struct tags *t, int idx, const uint8_t *s, uint32_t n)
{
    uint8_t *dst;

    if (idx < 0 || idx >= NTAGS || t->v[idx] != NULL || s == NULL) {
        return;
    }

    while (n > 0 && s[n - 1] == 0) {
        --n;
    }
    if (!n) {
        return;
    }

    dst = at_pool_alloc(n);
    if (dst == NULL) {
        return;
    }

    memcpy(dst, s, n);
    t->v[idx] = dst;
    t->n[idx] = (int)n;
}

void at_set_latin1(struct tags *t, int idx, const uint8_t *s, uint32_t n)
{
    uint32_t out_n;
    uint8_t *dst;
    uint32_t k;

    if (idx < 0 || idx >= NTAGS || t->v[idx] != NULL || s == NULL) {
        return;
    }

    while (n > 0 && (s[n - 1] == 0 || s[n - 1] == ' ')) {
        --n;
    }
    if (!n) {
        return;
    }

    out_n = 0;

    for (uint32_t i = 0; i < n; ++i) {
        out_n += (s[i] < 0x80u) ? 1u : 2u;
    }

    dst = at_pool_alloc(out_n);
    if (dst == NULL) {
        return;
    }

    k = 0;

    for (uint32_t i = 0; i < n; ++i) {
        uint8_t c = s[i];

        if (c < 0x80u) {
            dst[k++] = c;
        } else {
            dst[k++] = (uint8_t)(0xc0u | (c >> 6));
            dst[k++] = (uint8_t)(0x80u | (c & 0x3fu));
        }
    }

    t->v[idx] = dst;
    t->n[idx] = (int)k;
}

void at_set_utf16(struct tags *t, int idx, const uint8_t *s, uint32_t n, int be)
{
    uint32_t max_out;
    uint8_t *dst;
    uint32_t k;

    if (idx < 0 || idx >= NTAGS || t->v[idx] != NULL || s == NULL || n < 2) {
        return;
    }
    if (be < 0) {
        if (s[0] == 0xfeu && s[1] == 0xffu) {
            be = 1;
            s += 2;
            n -= 2;
        } else if (s[0] == 0xffu && s[1] == 0xfeu) {
            be = 0;
            s += 2;
            n -= 2;
        } else {
            be = 0;
        }
    }

    n &= ~1u;
    max_out = (n / 2u) * 3u + 4u;
    if (max_out > AT_POOL_CAP - at_pool_used) {
        max_out = AT_POOL_CAP - at_pool_used;
    }
    if (max_out < 4u) {
        return;
    }

    dst = ls_state.tagbuf + AT_POOL_BASE + at_pool_used;
    k = 0;

    for (uint32_t i = 0; i + 2 <= n && k + 4 <= max_out; i += 2) {
        uint32_t u = be ? ((uint32_t)s[i] << 8) | s[i + 1] : (uint32_t)s[i] | ((uint32_t)s[i + 1] << 8);

        if (u == 0) {
            break;
        }
        if (u >= 0xd800u && u <= 0xdbffu && i + 4 <= n) {
            uint32_t u2 =
                be ? ((uint32_t)s[i + 2] << 8) | s[i + 3] : (uint32_t)s[i + 2] | ((uint32_t)s[i + 3] << 8);
            if (u2 >= 0xdc00u && u2 <= 0xdfffu) {
                u = 0x10000u + (((u - 0xd800u) << 10) | (u2 - 0xdc00u));
                i += 2;
            }
        }
        k += utf8_encode(dst + k, u);
    }
    if (!k) {
        return;
    }

    at_pool_used += k;
    t->v[idx] = dst;
    t->n[idx] = (int)k;
}

void at_set_num_pair(struct tags *t, int idx, uint32_t a, uint32_t b)
{
    char temp[32];
    int len;

    if (!a || t->v[idx] != NULL) {
        return;
    }
    if (b) {
        len = LS_FORMAT(temp, sizeof(temp), "%u/%u", (unsigned)a, (unsigned)b);
    } else {
        len = LS_FORMAT(temp, sizeof(temp), "%u", (unsigned)a);
    }
    if (len > 0) {
        at_set_utf8(t, idx, (const uint8_t *)temp, (uint32_t)len);
    }
}

int at_parse_hex(const uint8_t **text, const uint8_t *end, uint64_t *value)
{
    const uint8_t *p = *text;
    int digits = 0;

    while (p < end && *p == ' ') {
        ++p;
    }

    *value = 0;
    for (; p < end && digits < 16; ++p, ++digits) {
        unsigned c = *p;

        if (c >= '0' && c <= '9') {
            c -= '0';
        } else if ((c | 32) >= 'a' && (c | 32) <= 'f') {
            c = (c | 32) - 'a' + 10;
        } else {
            break;
        }
        *value = *value << 4 | c;
    }

    *text = p;
    return digits > 0;
}

/* Use the tag reader's open file. FLAC strings can still point into tagbuf.
 * Mix every word of the image, including the tail, before sharing a cover. */
void finish_tags(int fd)
{
    uint32_t left;
    size_t saved;
    void *scratch;
    uint8_t *buf;
    const uint32_t *words;
    uint64_t hash;

    if (!ls_state.picture_needed || !ls_state.picture_size) {
        ls_close(fd);
        return;
    }

    left = ls_state.picture_size;
    saved = ls_state.scratch_used;
    scratch = alloc_scratch(WINDOW + ALIGNMENT);
    buf = scratch != NULL ? aligned_buffer(scratch) : NULL;
    words = (const uint32_t *)buf;
    hash = 14695981039346656037ULL;
    ls_state.picture_unsupported = 0;
    if (buf != NULL && ls_state.picture_offset <= INT32_MAX && left <= INT32_MAX - ls_state.picture_offset &&
        ls_seek(fd, ls_state.picture_offset) == (long)ls_state.picture_offset) {
        while (left) {
            uint32_t n = left < WINDOW ? left : WINDOW;
            uint32_t i;

            if (ls_read(fd, buf, n) != (long)n) {
                break;
            }
            if (left == ls_state.picture_size && n >= 8 && memcmp(buf, "\xff\xd8", 2) &&
                memcmp(buf, "\x89PNG\r\n\x1a\n", 8)) {
                ls_state.picture_unsupported = 1;
            }
            i = 0;
            for (; i + 4 <= n; i += 4) {
                hash = (hash ^ words[i / 4]) * 1099511628211ULL;
            }
            for (; i < n; ++i) {
                hash = (hash ^ buf[i]) * 1099511628211ULL;
            }
            left -= n;
        }
    }

    ls_state.scratch_used = saved;
    ls_state.picture_valid = !ls_close(fd) && !left;
    ls_state.picture_hash = hash;
}

int open_media(const char *path)
{
    int fd = ls_open_r(path);

    if (fd < 0) {
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "open failed code=%d", fd);
    }
    return fd;
}
