/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static int mip_cmp(const void *a, const void *b)
{
    const struct playlist_item *x = a, *y = b;

    if (x->id != y->id) {
        return x->id < y->id ? -1 : 1;
    }
    return (x->pos > y->pos) - (x->pos < y->pos);
}

int read_playlist(struct playlist *pl, uint32_t pos, uint32_t end)
{
    if (end - pos < 40 || db_copy(pos, pl->header, 40) < 0) {
        return fail("playlist bad");
    }

    pl->pos = pos;
    pl->len = read_le32(pl->header + 8);
    pl->hl = read_le32(pl->header + 4);
    pl->metadata = read_le32(pl->header + 12);
    pl->items = read_le32(pl->header + 16);
    if (pl->hl < 40 || pl->hl > pl->len || pl->len > end - pos || pl->metadata > (pl->len - pl->hl) / 16 ||
        pl->items > (pl->len - pl->hl) / 28) {
        return fail("playlist size bad");
    }

    return 0;
}

const uint8_t *child(uint32_t pos, uint32_t end, uint32_t min)
{
    const uint8_t *h;

    if (pos > end || end - pos < min) {
        return NULL;
    }

    h = db_at(pos, min);
    if (h == NULL || read_le32(h + 8) < min || read_le32(h + 8) > end - pos) {
        return NULL;
    }
    return h;
}

static int check_playlist_items(const struct playlist *pl)
{
    uint32_t off = pl->pos + pl->hl;
    uint32_t end = pl->pos + pl->len;

    for (uint32_t k = 0; k < pl->metadata + pl->items; ++k) {
        int item = k >= pl->metadata;
        const uint8_t *h = child(off, end, item ? 28 : 16);

        if (h == NULL || (item && memcmp(h, "mhip", 4))) {
            return fail("playlist item bad");
        }
        if (item && read_le32(h + 20) > ls_state.item_base) {
            ls_state.item_base = read_le32(h + 20);
        }
        if (item && pl->header[20] == 1 && read_le32(h + 8) > ls_state.item_max) {
            ls_state.item_max = read_le32(h + 8);
        }
        off += read_le32(h + 8);
    }

    return 0;
}

int playlist_limits(uint32_t *max_items)
{
    *max_items = ls_state.item_base = ls_state.item_max = 0;

    for (int s = 0; s < ls_state.section_count; ++s) {
        uint32_t pos;

        if (ls_state.sections[s].type != 2 && ls_state.sections[s].type != 3) {
            continue;
        }

        pos = ls_state.sections[s].body + ls_state.sections[s].list;
        for (uint32_t i = 0; i < ls_state.sections[s].count; ++i) {
            struct playlist pl;

            if (read_playlist(&pl, pos, ls_state.sections[s].body + ls_state.sections[s].bl) < 0) {
                return -1;
            }
            if (pl.header[20] == 1 && pl.items > *max_items) {
                *max_items = pl.items;
            }
            if (check_playlist_items(&pl) < 0) {
                return -1;
            }
            pos += pl.len;
        }
    }

    return 0;
}

int put_desktop_playlist(const struct playlist *pl)
{
    uint32_t start = pl->pos, pos = start + pl->hl, end = start + pl->len;

    for (uint32_t i = 0; i < pl->metadata + pl->items; ++i) {
        int item = i >= pl->metadata;
        const uint8_t *h = child(pos, end, item ? 28 : 16);
        uint32_t len;

        if (h == NULL) {
            return fail("playlist item bad");
        }

        len = read_le32(h + 8);
        if (item && !read_le32(h + 20)) {
            if (ls_state.next_item == UINT32_MAX) {
                return fail("playlist item IDs exhausted");
            }
            copy_db(start, pos + 20 - start);
            emit_u32(++ls_state.next_item);
            start = pos + 24;
        }
        pos += len;
    }

    copy_db(start, end - start);
    return 0;
}

static int put_item(const struct playlist_item *item, const struct track *track, uint32_t iid)
{
    uint8_t local[120];
    size_t saved = ls_state.scratch_used;
    uint8_t *buf = local;
    uint32_t len = item->len;

    if (len) {
        if (len > sizeof(local)) {
            TNEW(buf, len);
        }
        if (db_copy(item->pos, buf, len) < 0) {
            return -1;
        }
    } else {
        len = sizeof(local);
        memset(buf, 0, len);
        memcpy(buf, "mhip", 4);
        write_le32(buf + 4, 76);
        write_le32(buf + 8, len);
        write_le32(buf + 12, 1);
        write_le32(buf + 28, mac_time(ls_state.options->now));
        memcpy(buf + 76, "mhod", 4);
        write_le32(buf + 80, 24);
        write_le32(buf + 84, 44);
        write_le32(buf + 88, 100);
    }

    write_le32(buf + 20, iid);
    if (track != NULL) {
        write_le32(buf + 24, track->id);
        memcpy(buf + 44, track->dbid, 8);
    }
    if (read_le32(buf + 4) <= len - 28) {
        write_le32(buf + read_le32(buf + 4) + 24, iid);
    }

    emit_bytes(buf, len);
    ls_state.scratch_used = saved;
    return 0;
}

static int item_id_used(const uint32_t *ids, int count, uint32_t id)
{
    for (int i = 0; i < count; ++i) {
        if (ids[i] == id) {
            return 1;
        }
    }

    return 0;
}

int put_master(const struct playlist *pl, uint32_t *ix)
{
    static const int sorts[] = {3, 5, 4, 7, 0x12, 0x23, 0x24, 0x1d, 0x1e, 0x1f};
    uint32_t pos = pl->pos + pl->hl, end = pl->pos + pl->len, start = ls_state.output_pos, kept = 0;
    uint32_t cursor, max_seen;

    copy_db(pl->pos, pl->hl);

    for (uint32_t i = 0; i < pl->metadata; ++i) {
        const uint8_t *h = child(pos, end, 16);
        uint32_t len, type;

        if (h == NULL) {
            return fail("master playlist bad");
        }

        len = read_le32(h + 8);
        type = read_le32(h + 12);
        if (type != 52 && type != 53) {
            copy_db(pos, len);
            ++kept;
        }
        pos += len;
    }

    for (int i = 0; i < 10; ++i) {
        put_index(i, sorts[i], ix);
    }
    if (ls_state.o_mode == O_MEASURE) {
        ls_state.o_nj_have = 1;
    }

    ls_state.pattern = (struct playlist_item){0};

    for (uint32_t i = 0; i < pl->items; ++i) {
        const uint8_t *h = child(pos, end, 28);
        uint32_t len;

        if (h == NULL) {
            return fail("playlist item bad");
        }

        len = read_le32(h + 8);
        ls_state.items[i] = (struct playlist_item){read_le32(h + 24), pos, len, read_le32(h + 20)};
        if (!i && len >= 52 && read_le32(h + 4) >= 28 && read_le32(h + 4) <= len - 28) {
            ls_state.pattern = ls_state.items[i];
        }
        pos += len;
    }

    ls_qsort(ls_state.items, pl->items, sizeof(*ls_state.items), mip_cmp);
    cursor = 0;
    max_seen = 0;

    for (int t = 0; t < ls_state.track_count; ++t) {
        const struct playlist_item *old;
        int found;
        uint32_t iid;

        while (cursor < pl->items && ls_state.items[cursor].id <= ls_state.tracks[t].id) {
            ++cursor;
        }
        old = cursor ? &ls_state.items[cursor - 1] : NULL;
        found = old && old->id == ls_state.tracks[t].id;
        iid = found ? old->iid : 0;
        if (iid && iid <= max_seen && item_id_used(ix, t, iid)) {
            iid = 0;
        }
        if (iid) {
            copy_db(old->pos, old->len);
        } else {
            if (ls_state.next_item == UINT32_MAX) {
                return fail("playlist item IDs exhausted");
            }
            iid = ++ls_state.next_item;
            if (put_item(found ? old : &ls_state.pattern, found ? NULL : &ls_state.tracks[t], iid) < 0) {
                return -1;
            }
        }
        if (iid > max_seen) {
            max_seen = iid;
        }
        ix[t] = iid;
    }

    patch_u32(start + 8, ls_state.output_pos - start);
    patch_u32(start + 12, kept + 16);
    patch_u32(start + 16, ls_state.track_count);
    return 0;
}

/* Keep the last good playlist, dropping removed tracks. A zero timestamp forces
 * another read even when the file's modification time hasn't changed. */
int put_deferred_playlist(const struct playlist *pl)
{
    uint32_t start = ls_state.output_pos, pos = pl->pos + pl->hl, end = pl->pos + pl->len, kept = 0;

    for (uint32_t i = 0; i < pl->metadata; ++i) {
        const uint8_t *h = child(pos, end, 16);

        if (h == NULL) {
            return fail("playlist metadata bad");
        }

        pos += read_le32(h + 8);
    }

    copy_db(pl->pos, pos - pl->pos);

    for (uint32_t i = 0; i < pl->items; ++i) {
        const uint8_t *h = child(pos, end, 28);
        uint32_t len, id;
        int lo, hi;

        if (h == NULL) {
            return fail("playlist item bad");
        }

        len = read_le32(h + 8);
        id = read_le32(h + 24);
        lo = 0;
        hi = ls_state.track_count;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (ls_state.tracks[mid].id < id) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < ls_state.track_count && ls_state.tracks[lo].id == id) {
            copy_db(pos, len);
            ++kept;
        }
        pos += len;
    }

    patch_u32(start + 8, ls_state.output_pos - start);
    patch_u32(start + 16, kept);
    patch_u32(start + 24, 0);
    return 0;
}

/* Writes one of our playlists, using the master's item layout. */
int put_playlist(const struct playlist *master, const struct playlist_source *pl)
{
    uint32_t pos = master->pos + master->hl, start = ls_state.output_pos, kept = 1;
    uint8_t namebuf[40 + 2 * 256], header[40];
    uint8_t *end;

    memcpy(header, master->header, sizeof(header));
    header[20] = 0;
    write_le32(header + 16, pl->ntix);
    write_le32(header + 24, mac_time(pl->mtime));
    write_le32(header + 28, (uint32_t)pl->id);
    write_le32(header + 32, (uint32_t)(pl->id >> 32));
    emit_bytes(header, sizeof(header));
    copy_db(master->pos + 40, master->hl - 40);
    if (master->hl >= 0x4c) {
        /* Classic repeats the playlist ID in the extended header. */
        patch_u32(start + 0x44, (uint32_t)pl->id);
        patch_u32(start + 0x48, (uint32_t)(pl->id >> 32));
    }

    end = put_mhod(namebuf, 1, (const uint8_t *)pl->name, pl->nameln > 255 ? 255 : pl->nameln, 0);
    emit_bytes(namebuf, end - namebuf);

    for (uint32_t i = 0; i < master->metadata; ++i) {
        const uint8_t *h = child(pos, master->pos + master->len, 16);
        uint32_t len, type;

        if (h == NULL) {
            return fail("master playlist bad");
        }

        len = read_le32(h + 8);
        type = read_le32(h + 12);
        if (type == 100 || type == 102) {
            copy_db(pos, len);
            ++kept;
        }
        pos += len;
    }

    for (int k = 0; k < pl->ntix; ++k) {
        if (ls_state.next_item == UINT32_MAX) {
            return fail("playlist item IDs exhausted");
        }
        if (put_item(&ls_state.pattern, &ls_state.tracks[pl->tix[k]], ++ls_state.next_item) < 0) {
            return -1;
        }
    }

    patch_u32(start + 8, ls_state.output_pos - start);
    patch_u32(start + 12, kept);
    return 0;
}
