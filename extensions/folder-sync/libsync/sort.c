/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static int sort_st;

static const char *sort_fields(int st)
{
    switch (st) {
    case 3:
        return "T";
    case 4:
        return "LDNT";
    case 5:
        return "RLDNT";
    case 7:
        return "GRLDNT";
    case 0x12:
        return "CLDNT";
    case 0x23:
    case 0x24:
        return "ALDNT";
    default:
        return "";
    }
}

static int scmp(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)
{
    uint32_t i;

    for (i = 0; i + 1 < an && i + 1 < bn; i += 2) {
        uint32_t x = lowercase(read_le16(a + i)), y = lowercase(read_le16(b + i));

        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return (an > bn) - (an < bn);
}

static int idx_cmp(const void *pa, const void *pb)
{
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    const struct key *x = &ls_state.keys[a], *y = &ls_state.keys[b];

    for (const char *f = sort_fields(sort_st); *f; ++f) {
        int c = 0, i;

        switch (*f) {
        case 'D':
            if (x->cd != y->cd) {
                return x->cd < y->cd ? -1 : 1;
            }
            continue;
        case 'N':
            if (x->tn != y->tn) {
                return x->tn < y->tn ? -1 : 1;
            }
            continue;
        case 'A': {
            int ix = x->n[5] ? 5 : 2, iy = y->n[5] ? 5 : 2;
            c = scmp(x->s[ix], x->n[ix], y->s[iy], y->n[iy]);
            break;
        }

        default:
            i = *f == 'T' ? 0 : *f == 'L' ? 1 : *f == 'R' ? 2 : *f == 'G' ? 3 : 4;
            c = scmp(x->s[i], x->n[i], y->s[i], y->n[i]);
        }
        if (c) {
            return c;
        }
    }

    return (a > b) - (a < b); /* stable, like Python's sort */
}

static uint32_t letter(const struct key *k, int st)
{
    int i = st == 3 ? 0 : st == 4 ? 1 : st == 5 ? 2 : st == 7 ? 3 : st == 0x12 ? 4 : -1;

    if (i < 0) {
        return 0;
    }

    for (uint32_t o = 0; o + 1 < k->n[i]; o += 2) {
        uint32_t c = read_le16(k->s[i] + o);

        if (c >= 0xd800 && c <= 0xdbff && o + 3 < k->n[i]) {
            c = 0x10000 + ((c - 0xd800) << 10) + (read_le16(k->s[i] + o + 2) - 0xdc00);
            o += 2;
        }
        if (is_alnum(c)) {
            return is_digit(c) ? 0 : (uppercase(c) & 0xffff);
        }
    }

    return 0;
}

static void sort_track_index(int st, uint32_t *ix)
{
    uint32_t i;

    for (i = 0; i < (uint32_t)ls_state.track_count; ++i) {
        ix[i] = i;
    }

    sort_st = st;
    if (*sort_fields(st)) {
        ls_qsort(ix, ls_state.track_count, sizeof(*ix), idx_cmp);
    }
}

static uint32_t count_jumps(int st, const uint32_t *ix)
{
    uint32_t previous = 0, count = 0;

    for (uint32_t i = 0; i < (uint32_t)ls_state.track_count; ++i) {
        uint32_t current = letter(&ls_state.keys[ix[i]], st);

        if (!i || current != previous) {
            ++count;
            previous = current;
        }
    }

    return count;
}

static uint32_t measure_jumps(int st, uint32_t *ix)
{
    if (!*sort_fields(st)) {
        return ls_state.track_count ? 1u : 0u;
    }

    sort_track_index(st, ix);
    return count_jumps(st, ix);
}

int put_index(int si, int st, uint32_t *ix)
{
    uint32_t nj = 0, L = 0, i;
    int has53 = (st == 3 || st == 5 || st == 4 || st == 7 || st == 0x12 || st == 0x1d);

    if (ls_state.o_mode == O_MEASURE) {
        ls_state.output_pos += 4u * (uint32_t)ls_state.track_count + 72u;
        if (!has53) {
            return 0;
        }
        if (!ls_state.o_nj_have) {
            ls_state.o_nj[si] = measure_jumps(st, ix);
        }
        ls_state.output_pos += 12u * ls_state.o_nj[si] + 40u;
        return 0;
    }
    if (st != 0x24) { /* 0x24 immediately follows 0x23 with identical sort order "ALDNT" */
        sort_track_index(st, ix);
    }

    emit_bytes("mhod", 4);
    emit_u32(24);
    emit_u32(4 * ls_state.track_count + 72);
    emit_u32(52);
    emit_u32(0);
    emit_u32(0);
    emit_u32(st);
    emit_u32(ls_state.track_count);
    emit_bytes(NULL, 40);

    for (i = 0; i < (uint32_t)ls_state.track_count;) {
        uint8_t chunk[256];
        uint32_t k = 0;

        while (i < (uint32_t)ls_state.track_count && k < 64) {
            write_le32(chunk + k * 4, ix[i++]);
            ++k;
        }
        emit_bytes(chunk, k * 4);
    }
    if (!has53) {
        return 0;
    }

    nj = count_jumps(st, ix);
    emit_bytes("mhod", 4);
    emit_u32(24);
    emit_u32(12 * nj + 40);
    emit_u32(53);
    emit_u32(0);
    emit_u32(0);
    emit_u32(st);
    emit_u32(nj);
    emit_bytes(NULL, 8);

    for (i = 0; i < (uint32_t)ls_state.track_count;) {
        uint32_t j = i;
        uint8_t e[12];

        L = letter(&ls_state.keys[ix[i]], st);
        while (j < (uint32_t)ls_state.track_count && letter(&ls_state.keys[ix[j]], st) == L) {
            ++j;
        }

        write_le16(e, L);
        write_le16(e + 2, 0);
        write_le32(e + 4, i);
        write_le32(e + 8, j - i);
        emit_bytes(e, 12);
        i = j;
    }

    return 0;
}
