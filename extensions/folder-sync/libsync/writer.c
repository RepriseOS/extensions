/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static int fixup_cmp(const void *a, const void *b)
{
    uint32_t x = ((const struct fixup *)a)->off, y = ((const struct fixup *)b)->off;
    return (x > y) - (x < y);
}

static void ow_raw(const void *d, uint32_t n)
{
    const uint8_t *p = d;

    while (n && !ls_state.output_error) {
        long chunk = n > 0x40000u ? 0x40000L : (long)n;
        long k = ls_write(ls_state.o_wfd, p, chunk);

        if (k <= 0) {
            ls_state.output_error = 1;
            return;
        }
        p += k;
        n -= (uint32_t)k;
    }
}

static void ow_flush(void)
{
    if (ls_state.o_wused && !ls_state.output_error) {
        ow_raw(ls_state.o_wbuf, ls_state.o_wused);
        ls_state.o_wused = 0;
    }
}

static void write_bytes(uint32_t pos, const void *d, uint32_t n)
{
    const uint8_t *p = d;

    if (ls_state.output_error || !n) {
        return;
    }
    if (ls_state.o_mode == O_HASH) {
        h58_upd(&ls_state.o_h58, pos, d, n);
        return;
    }
    if (ls_state.o_mode == O_WRITE) {
        while (n && !ls_state.output_error) {
            uint32_t room;
            uint32_t take;

            if (ls_state.o_wused == 0 && p != NULL && n >= ls_state.o_wcap) {
                ow_raw(p, n);
                return;
            }
            room = ls_state.o_wcap - ls_state.o_wused;
            take = n < room ? n : room;
            if (p != NULL) {
                memcpy(ls_state.o_wbuf + ls_state.o_wused, p, take);
                p += take;
            } else {
                memset(ls_state.o_wbuf + ls_state.o_wused, 0, take);
            }
            ls_state.o_wused += take;
            n -= take;
            if (ls_state.o_wused == ls_state.o_wcap) {
                ow_flush();
            }
        }
    }
}

void emit_bytes(const void *d, uint32_t n)
{
    const uint8_t *p = d;

    if (ls_state.output_error || !n) {
        return;
    }
    if (ls_state.o_mode == O_MEASURE) {
        ls_state.output_pos += n;
        return;
    }

    while (ls_state.fixup_index < ls_state.fixup_count &&
           ls_state.fixups[ls_state.fixup_index].off + 4 <= ls_state.output_pos) {
        ++ls_state.fixup_index;
    }
    if (ls_state.fixup_index >= ls_state.fixup_count ||
        ls_state.output_pos + n <= ls_state.fixups[ls_state.fixup_index].off) {
        write_bytes(ls_state.output_pos, p, n);
        ls_state.output_pos += n;
        return;
    }

    while (n && !ls_state.output_error) {
        while (ls_state.fixup_index < ls_state.fixup_count &&
               ls_state.fixups[ls_state.fixup_index].off + 4 <= ls_state.output_pos) {
            ++ls_state.fixup_index;
        }
        if (ls_state.fixup_index >= ls_state.fixup_count ||
            ls_state.output_pos + n <= ls_state.fixups[ls_state.fixup_index].off) {
            write_bytes(ls_state.output_pos, p, n);
            ls_state.output_pos += n;
            break;
        }
        if (ls_state.output_pos < ls_state.fixups[ls_state.fixup_index].off) {
            uint32_t pre = ls_state.fixups[ls_state.fixup_index].off - ls_state.output_pos;
            write_bytes(ls_state.output_pos, p, pre);
            ls_state.output_pos += pre;
            if (p != NULL) {
                p += pre;
            }
            n -= pre;
            continue;
        }

        {
            uint8_t fb[4];
            uint32_t foff = ls_state.output_pos - ls_state.fixups[ls_state.fixup_index].off;
            uint32_t take = 4 - foff;
            if (take > n) {
                take = n;
            }
            write_le32(fb, ls_state.fixups[ls_state.fixup_index].val);
            write_bytes(ls_state.output_pos, fb + foff, take);
            ls_state.output_pos += take;
            if (p != NULL) {
                p += take;
            }
            n -= take;
        }
    }
}

void emit_u32(uint32_t v)
{
    uint8_t b[4];

    write_le32(b, v);
    emit_bytes(b, 4);
}

void patch_u32(uint32_t at, uint32_t v)
{
    if (ls_state.o_mode != O_MEASURE || ls_state.output_error) {
        return;
    }
    if (ls_state.fixup_count >= ls_state.fix_capacity) {
        ls_state.output_error = 1;
        return;
    }

    ls_state.fixups[ls_state.fixup_count].off = at;
    ls_state.fixups[ls_state.fixup_count].val = v;
    ++ls_state.fixup_count;
}

void copy_db(uint32_t pos, uint32_t bytes)
{
    if (ls_state.o_mode == O_MEASURE) {
        emit_bytes(NULL, bytes);
        return;
    }

    while (bytes && !ls_state.output_error) {
        const uint8_t *p = db_at(pos, 1);
        struct reader *r;
        uint32_t part;

        if (p == NULL) {
            ls_state.output_error = 1;
            return;
        }
        r = pos & STAGED_ROW ? &ls_state.rows : &ls_state.source;
        part = r->base + r->valid - (pos & ~STAGED_ROW);
        if (part > bytes) {
            part = bytes;
        }
        emit_bytes(p, part);
        pos += part;
        bytes -= part;
    }
}

void put_album(const struct album *a)
{
    if (a->p != NULL) {
        emit_bytes(a->p, a->len);
    } else {
        copy_db(a->offset, a->len);
    }
}

static int mark_referenced_albums(uint8_t *al_used)
{
    size_t tmap = ls_state.scratch_used;
    struct aid_map *am;

    TNEW(am, (ls_state.album_count + 1) * sizeof(*am));

    for (int a = 0; a < ls_state.album_count; ++a) {
        am[a].id = ls_state.albums[a].id;
        am[a].idx = a;
    }

    ls_qsort(am, (size_t)ls_state.album_count, sizeof(*am), aid_map_cmp);

    for (int t = 0; t < ls_state.track_count; ++t) {
        uint32_t aid = ls_state.tracks[t].album;
        int lo = 0, hi = ls_state.album_count;

        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (am[mid].id < aid) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        while (lo < ls_state.album_count && am[lo].id == aid) {
            al_used[am[lo].idx] = 1;
            ++lo;
        }
    }

    ls_state.scratch_used = tmap;
    return 0;
}

int build_db(const char *out_path)
{
    uint32_t *ix, total_len;
    uint8_t *al_used;
    size_t tsave = ls_state.scratch_used, torders, vsz, avail, reserve, half;

    uint32_t max_items;
    uint8_t *img, *vscratch;
    const uint8_t *fwid;
    uint32_t chunk;
    int status;

    TNEW(ls_state.keys, (ls_state.track_count + 1) * sizeof(*ls_state.keys));
    TNEW(ix, (ls_state.track_count + 1) * sizeof(*ix));

    if (playlist_limits(&max_items) < 0) {
        return -1;
    }

    TNEW(ls_state.items, (max_items + 1) * sizeof(*ls_state.items));
    /* Up to four patches per playlist in each of the two playlist sections. */
    ls_state.fix_capacity = 1024 + 8 * (uint32_t)ls_state.playlist_count;
    TNEW(ls_state.fixups, ls_state.fix_capacity * sizeof(*ls_state.fixups));
    TNEW(al_used, (ls_state.album_count + 1) * sizeof(*al_used));
    memset(al_used, 0, (size_t)(ls_state.album_count + 1));

    if (ls_state.album_count > 0 && mark_referenced_albums(al_used) < 0) {
        return -1;
    }

    for (int t = 0; t < ls_state.track_count; ++t) {
        static const uint32_t types[6] = {1, 3, 4, 5, 12, 22};
        const uint8_t *h = ls_state.tracks[t].h;

        if (h != NULL) {
            for (int j = 0; j < 6; ++j) {
                mhod_find(ls_state.tracks[t].m, ls_state.tracks[t].ml, types[j], &ls_state.keys[t].s[j],
                          &ls_state.keys[t].n[j]);
            }
        } else {
            h = db_at(ls_state.tracks[t].offset, 0x60);
            if (h == NULL) {
                return -1;
            }
        }
        ls_state.keys[t].cd = read_le32(h + 0x5c);
        ls_state.keys[t].tn = read_le32(h + 0x2c);
        if (ls_state.tracks[t].h == NULL &&
            disk_strings(ls_state.tracks[t].offset + ls_state.tracks[t].hl, ls_state.tracks[t].ml, types, 6,
                         ls_state.keys[t].s, ls_state.keys[t].n, 1, t ? &ls_state.keys[t - 1] : NULL) < 0) {
            return -1;
        }
    }

    /* The passes copy a long master item through scratch. put_master fills the items
     * after its indexes, so sorting may use their space. */
    reserve = ls_state.item_max > 0 ? ls_state.item_max + 8 : 0;
    half = ls_state.track_count / 2 * sizeof(*ix);
    ls_state.order_scratch = NULL;
    if (half <= (max_items + 1) * sizeof(*ls_state.items)) {
        ls_state.order_scratch = (uint32_t *)ls_state.items;
        half = 0;
    }

    /* The 4-64 KiB buffer of the write pass. The space for sorting follows it and goes
     * before verification. */
    avail = ls_state.capacity - ls_state.used - ls_state.scratch_used;
    avail = avail > reserve + half + 8 ? avail - reserve - half - 8 : 0;
    ls_state.o_wcap = avail >= 65536u + ALIGNMENT ? 65536u : (avail >= 16384u + ALIGNMENT ? 16384u : 4096u);
    TNEW(ls_state.o_wbuf, ls_state.o_wcap + ALIGNMENT - 1);
    ls_state.o_wbuf = aligned_buffer(ls_state.o_wbuf);
    torders = ls_state.scratch_used;
    if (half && half + 8 + reserve <= ls_state.capacity - ls_state.used - ls_state.scratch_used) {
        ls_state.order_scratch = alloc_scratch(half);
    }
    rank_keys(ix);
    keep_orders(reserve);

    /* Pass 1: measure total size and collect section/playlist length fixups. */
    ls_state.o_mode = O_MEASURE;
    ls_state.fixup_count = 0;
    ls_state.output_error = 0;
    ls_state.o_nj_have = 0;
    if (emit_db_body(ix, al_used) < 0) {
        ls_state.scratch_used = tsave;
        return ls_state.output_error ? fail("too many playlists/sections") : -1;
    }

    total_len = ls_state.output_pos;
    if (total_len > MAX_DB_SIZE) {
        return fail("new iTunesDB too large");
    }

    ls_qsort(ls_state.fixups, ls_state.fixup_count, sizeof(*ls_state.fixups), fixup_cmp);

    /* Pass 2: hash unsigned images too so verification covers all track data. */
    memset(ls_state.o_hash, 0, sizeof(ls_state.o_hash));

    ls_state.stage = "hash database";
    ls_state.o_mode = O_HASH;
    ls_state.output_error = 0;
    h58_init(&ls_state.o_h58, ls_state.options->fwid);
    if (emit_db_body(ix, al_used) < 0 || ls_state.output_pos != total_len) {
        ls_state.scratch_used = tsave;
        return fail("error hashing iTunesDB");
    }

    h58_fin(&ls_state.o_h58, ls_state.o_hash);

    if (out_path == NULL) {
        ls_state.result->verified = 1;
        ls_state.scratch_used = tsave;
        return 0;
    }

    /* Pass 3: stream the database through the buffer. */
    ls_state.stage = "write database";
    ls_state.o_wfd = ls_open_w(out_path);
    if (ls_state.o_wfd < 0) {
        ls_state.scratch_used = tsave;
        return fail("can't create new iTunesDB");
    }

    ls_state.o_mode = O_WRITE;
    ls_state.o_wused = 0;
    ls_state.output_error = 0;
    if (emit_db_body(ix, al_used) < 0) {
        ls_close(ls_state.o_wfd);
        ls_remove(out_path);
        ls_state.scratch_used = tsave;
        return fail("can't write new iTunesDB");
    }

    ow_flush();
    if (ls_close(ls_state.o_wfd) < 0 || ls_state.output_error || ls_state.output_pos != total_len) {
        ls_remove(out_path);
        ls_state.scratch_used = tsave;
        return fail("can't write new iTunesDB");
    }

    ls_state.scratch_used = torders;

    /* When the full schema check fits, reuse the bytes verified by hash58. */
    img = NULL;
    vscratch = NULL;
    vsz = 64 * 1024 + 48 * (size_t)(ls_state.track_count + ls_state.album_count + 1);

    for (int i = 0; i < ls_state.playlist_count; ++i) {
        vsz += 4 * (size_t)ls_state.playlists[i].ntix;
    }

    avail = ls_state.capacity - ls_state.used - ls_state.scratch_used;
    if ((size_t)total_len + vsz + ALIGNMENT + 64 <= avail) {
        TNEW(img, total_len);
        TNEW(vscratch, vsz);
    }

    fwid = ls_state.unsigned_db ? NULL : ls_state.options->fwid;
    chunk = ls_state.o_wcap < WINDOW ? ls_state.o_wcap : WINDOW;

    ls_state.stage = "verify database";
    status = verify_stream(out_path, total_len, fwid, img, chunk);
    if (status > 0) {
        ls_diagnostic("retry database verification");
        status = verify_stream(out_path, total_len, fwid, img, RETRY_BYTES);
    }
    if (status || (img != NULL && ls_verify(img, total_len, fwid, ls_state.tmpl_hl >= LS_MARK + 16,
                                            ls_state.result->skipped, ls_state.result->playlists, vscratch,
                                            vsz, ls_state.result->msg, sizeof(ls_state.result->msg)) < 0)) {
        ls_state.scratch_used = tsave;
        return -1;
    }

    ls_state.result->verified = 1;
    ls_state.scratch_used = tsave;
    return 0;
}
