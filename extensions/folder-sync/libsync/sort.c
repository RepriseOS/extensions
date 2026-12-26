/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* A track's rank[] fields: title, album, artist, genre, composer, album artist or
 * artist, disc and track number. */
static const char *sort_fields(int st)
{
    switch (st) {
    case 3:
        return "0";
    case 4:
        return "1670";
    case 5:
        return "21670";
    case 7:
        return "321670";
    case 0x12:
        return "41670";
    case 0x23:
    case 0x24:
        return "51670";
    default:
        return "";
    }
}

static int scmp(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)
{
    uint32_t i;

    if (a == b && an == bn) {
        return 0;
    }
    for (i = 0; i + 1 < an && i + 1 < bn; i += 2) {
        uint32_t x = read_le16(a + i), y = read_le16(b + i);

        if (x == y) {
            continue;
        }
        x = lowercase(x);
        y = lowercase(y);
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return (an > bn) - (an < bn);
}

static int compare_field; /* The text field rank_keys() sorts by */

static int compare_text(uint32_t a, uint32_t b)
{
    const struct key *x = &ls_state.keys[a], *y = &ls_state.keys[b];
    return scmp(x->s[compare_field], x->n[compare_field], y->s[compare_field], y->n[compare_field]);
}

static const char *compare_fields; /* The fields of the index being sorted */

static int compare_ranks(uint32_t a, uint32_t b)
{
    const uint32_t *x = ls_state.keys[a].rank, *y = ls_state.keys[b].rank;

    for (const char *f = compare_fields; *f; ++f) {
        int i = *f - '0';
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

/* Halves already in order take one comparison. */
static void merge_order(uint32_t *ix, uint32_t count, int (*compare)(uint32_t, uint32_t))
{
    uint32_t *left = ls_state.order_scratch;
    uint32_t middle = count / 2, i = 0, right = middle, out = 0;

    if (count < 2) {
        return;
    }

    merge_order(ix, middle, compare);
    merge_order(ix + middle, count - middle, compare);
    if (compare(ix[middle - 1], ix[middle]) <= 0) {
        return;
    }

    memcpy(left, ix, middle * sizeof(*ix));
    while (i < middle && right < count) {
        ix[out++] = compare(left[i], ix[right]) <= 0 ? left[i++] : ix[right++];
    }
    memcpy(ix + out, left + i, (middle - i) * sizeof(*ix));
}

static int (*compare_tracks)(uint32_t, uint32_t); /* What the sort in place compares by */

static int compare_places(const void *pa, const void *pb)
{
    uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    int c = compare_tracks(a, b);
    return c ? c : (a > b) - (a < b);
}

/* Sorts an ascending track list, equal tracks by number. In place without scratch. */
static void sort_order(uint32_t *ix, uint32_t count, int (*compare)(uint32_t, uint32_t))
{
    if (ls_state.order_scratch != NULL) {
        merge_order(ix, count, compare);
        return;
    }
    compare_tracks = compare;
    ls_qsort(ix, count, sizeof(*ix), compare_places);
}

static uint32_t first_letter(const uint8_t *s, uint32_t n)
{
    for (uint32_t o = 0; o + 1 < n; o += 2) {
        uint32_t c = read_le16(s + o);

        if (c >= 0xd800 && c <= 0xdbff && o + 3 < n) {
            c = 0x10000 + ((c - 0xd800) << 10) + (read_le16(s + o + 2) - 0xdc00);
            o += 2;
        }
        if (is_alnum(c)) {
            return is_digit(c) ? 0 : (uppercase(c) & 0xffff);
        }
    }

    return 0;
}

/* Every index then sorts by numbers. Each text field is sorted once. */
void rank_keys(uint32_t *ix)
{
    uint32_t count = ls_state.track_count;

    for (uint32_t i = 0; i < count; ++i) {
        struct key *k = &ls_state.keys[i];
        if (!k->n[5]) {
            k->s[5] = k->s[2];
            k->n[5] = k->n[2];
        }
        ix[i] = i;
    }

    for (compare_field = 0; compare_field < 6; ++compare_field) {
        uint32_t rank = 0;

        /* Starts from the order of the field before. Equal texts may take any order. */
        sort_order(ix, count, compare_text);
        for (uint32_t i = 0; i < count; ++i) {
            struct key *k = &ls_state.keys[ix[i]];
            /* The next text is still there: only this one gives way to its place. */
            uint32_t next = i + 1 < count && compare_text(ix[i], ix[i + 1]);
            uint32_t letter = first_letter(k->s[compare_field], k->n[compare_field]);
            k->letter[compare_field] = letter;
            k->rank[compare_field] = rank;
            rank += next;
        }
    }
}

/* Room for each index's order across the passes and both playlist sections. An index
 * without room is sorted whenever it is written. `reserve` bytes stay free. */
void keep_orders(size_t reserve)
{
    size_t bytes = ls_state.track_count * sizeof(uint32_t);

    for (int i = 0; i < 6; ++i) {
        ls_state.order_ready[i] = 0;
        ls_state.orders[i] = NULL;
        if (bytes + 8 + reserve <= ls_state.capacity - ls_state.used - ls_state.scratch_used) {
            ls_state.orders[i] = alloc_scratch(bytes);
        }
    }
}

static uint32_t letter(const struct key *k, int st)
{
    const char *f = sort_fields(st);
    return *f ? k->letter[*f - '0'] : 0;
}

/* The track order of index `si`, in ix when it has no room of its own. The first six
 * indexes are the sorted ones. */
static const uint32_t *track_index(int si, int st, uint32_t *ix)
{
    if (si < 6 && ls_state.orders[si] != NULL) {
        ix = ls_state.orders[si];
        if (ls_state.order_ready[si]) {
            return ix;
        }
        ls_state.order_ready[si] = 1;
    }
    for (uint32_t i = 0; i < (uint32_t)ls_state.track_count; ++i) {
        ix[i] = i;
    }

    compare_fields = sort_fields(st);
    if (*compare_fields) {
        sort_order(ix, ls_state.track_count, compare_ranks);
    }
    return ix;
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

static uint32_t measure_jumps(int si, int st, uint32_t *ix)
{
    if (!*sort_fields(st)) {
        return ls_state.track_count ? 1u : 0u;
    }

    return count_jumps(st, track_index(si, st, ix));
}

int put_index(int si, int st, uint32_t *work)
{
    const uint32_t *ix;
    uint32_t nj = 0, L = 0, i;
    int has53 = (st == 3 || st == 5 || st == 4 || st == 7 || st == 0x12 || st == 0x1d);

    if (ls_state.o_mode == O_MEASURE) {
        ls_state.output_pos += 4u * (uint32_t)ls_state.track_count + 72u;
        if (!has53) {
            return 0;
        }
        if (!ls_state.o_nj_have) {
            ls_state.o_nj[si] = measure_jumps(si, st, work);
        }
        ls_state.output_pos += 12u * ls_state.o_nj[si] + 40u;
        return 0;
    }
    /* 0x24 has the order of 0x23, which precedes it. */
    ix = track_index(st == 0x24 ? si - 1 : si, st, work);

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
