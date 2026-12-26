/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "verify.h"

/* Counts and unique item IDs belong to one playlist dataset. */
struct playlist_check {
    uint32_t masters;
    uint32_t managed;
    uint32_t *item_ids;
    uint32_t items;
};

struct playlist_bounds {
    uint32_t offset;
    uint32_t end;
    int master;
    int podcast;
};

static int verify_sort_index(struct verify_context *ctx, uint32_t offset, uint32_t size, uint32_t *sorts)
{
    static const uint32_t sort_types[] = {3, 5, 4, 7, 0x12, 0x23, 0x24, 0x1d, 0x1e, 0x1f};
    const uint8_t *record = ctx->db + offset;
    size_t saved = ctx->used;
    uint32_t type, count, bit = 0;
    uint8_t *seen;

    if (size < 72) {
        return verify_error(ctx, "sort index size", offset);
    }

    type = read_le32(record + 24);
    count = read_le32(record + 28);
    if (count != ctx->track_count || count > (size - 72) / 4) {
        return verify_error(ctx, "sort index size", offset);
    }

    for (size_t slot = 0; slot < sizeof(sort_types) / sizeof(sort_types[0]); ++slot) {
        if (sort_types[slot] == type) {
            bit = 1u << slot;
            break;
        }
    }
    if (!bit || (*sorts & bit)) {
        return verify_error(ctx, "sort index type", offset);
    }

    *sorts |= bit;
    seen = verify_alloc(ctx, count, sizeof(*seen));
    if (seen == NULL) {
        return verify_error(ctx, "out of memory", 0);
    }

    memset(seen, 0, count);

    for (uint32_t index = 0; index < count; ++index) {
        uint32_t track = read_le32(record + 72 + 4 * index);

        if (track >= count || seen[track]) {
            return verify_error(ctx, "sort index not a permutation", offset);
        }

        seen[track] = 1;
    }

    ctx->used = saved;
    return 0;
}

static int verify_letter_table(const struct verify_context *ctx, uint32_t offset, uint32_t size)
{
    const uint8_t *record = ctx->db + offset;
    uint32_t count, next = 0;

    if (size < 40) {
        return verify_error(ctx, "letter table size", offset);
    }

    count = read_le32(record + 28);
    if (count > (size - 40) / 12) {
        return verify_error(ctx, "letter table size", offset);
    }

    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t *entry = record + 40 + 12 * index;
        uint32_t tracks = read_le32(entry + 8);

        if (read_le32(entry + 4) != next) {
            return verify_error(ctx, "letter table not contiguous", offset);
        }
        if (tracks > UINT32_MAX - next) {
            return verify_error(ctx, "letter table doesn't cover the tracks", offset);
        }

        next += tracks;
    }
    if (next != ctx->track_count) {
        return verify_error(ctx, "letter table doesn't cover the tracks", offset);
    }

    return 0;
}

static int verify_playlist_metadata(struct verify_context *ctx, const struct playlist_bounds *playlist,
                                    uint32_t *cursor, uint32_t count)
{
    uint32_t sorts = 0;

    for (uint32_t index = 0; index < count; ++index) {
        uint32_t offset = *cursor, size, type;
        const uint8_t *record = ctx->db + offset;

        if (playlist->end - offset < 24 || memcmp(record, "mhod", 4)) {
            return verify_error(ctx, "playlist record header", offset);
        }

        size = read_le32(record + 8);
        type = read_le32(record + 12);
        if (size < 24 || size > playlist->end - offset) {
            return verify_error(ctx, "playlist record length", offset);
        }

        *cursor += size;
        if (!playlist->master) {
            continue;
        }
        if (type == 52 && verify_sort_index(ctx, offset, size, &sorts) < 0) {
            return -1;
        }
        if (type == 53 && verify_letter_table(ctx, offset, size) < 0) {
            return -1;
        }
    }
    if (playlist->master && sorts != 0x3ff) {
        return verify_error(ctx, "master playlist sort indexes", playlist->offset);
    }

    return 0;
}

static int verify_playlist_items(const struct verify_context *ctx, const struct playlist_bounds *playlist,
                                 struct playlist_check *check, uint32_t offset, uint32_t count)
{
    if (playlist->master && count != ctx->track_count) {
        return verify_error(ctx, "master playlist item count", playlist->offset);
    }

    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t *item = ctx->db + offset;
        uint32_t size, header_size, id, track;
        int group;

        if (playlist->end - offset < 28 || memcmp(item, "mhip", 4)) {
            return verify_error(ctx, "item header", offset);
        }

        size = read_le32(item + 8);
        header_size = read_le32(item + 4);
        if (size > playlist->end - offset || header_size < 28 || header_size > size) {
            return verify_error(ctx, "item length", offset);
        }

        id = read_le32(item + 20);
        track = read_le32(item + 24);
        if (!id) {
            return verify_error(ctx, "item id 0", offset);
        }

        /* Podcast group headings name a show and have no episode track ID. */
        group = playlist->podcast && (read_le16(item + 0x10) & 0x100) && !track;
        if (playlist->master && track != ctx->track_ids[index]) {
            return verify_error(ctx, "master item out of step with the track list", offset);
        }
        if (!playlist->master && !group && !contains_id(ctx->sorted_tracks, ctx->track_count, track)) {
            return verify_error(ctx, "item for a track that doesn't exist", offset);
        }

        check->item_ids[check->items++] = id;
        offset += size;
    }
    if (offset != playlist->end) {
        return verify_error(ctx, "playlist records don't fill it", playlist->offset);
    }

    return 0;
}

static int verify_playlist(struct verify_context *ctx, struct playlist_check *check, uint32_t offset,
                           uint32_t type)
{
    const uint8_t *header = ctx->db + offset;
    uint32_t header_size = read_le32(header + 4), size = read_le32(header + 8), cursor;
    struct playlist_bounds playlist = {.offset = offset, .end = offset + size, .master = header[20] == 1};

    if (header_size < 0x24 || header_size > size) {
        return verify_error(ctx, "playlist header length", offset);
    }

    playlist.podcast = type == 3 && header_size >= 0x2c && (read_le16(header + 0x2a) & 1);
    if (playlist.master) {
        ++check->masters;
    } else if (size >= 0x28 && managed_playlist(read_le32(header + 0x20))) {
        ++check->managed;
    }

    cursor = offset + header_size;
    if (verify_playlist_metadata(ctx, &playlist, &cursor, read_le32(header + 12)) < 0) {
        return -1;
    }
    return verify_playlist_items(ctx, &playlist, check, cursor, read_le32(header + 16));
}

static int allocate_item_ids(struct verify_context *ctx, struct playlist_check *check, uint32_t offset,
                             uint32_t end, uint32_t count)
{
    uint32_t total = 0;

    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t *header = ctx->db + offset;
        uint32_t size, items;

        if (end - offset < 24 || memcmp(header, "mhyp", 4)) {
            return verify_error(ctx, "playlist header", offset);
        }

        size = read_le32(header + 8);
        if (size < 24 || size > end - offset) {
            return verify_error(ctx, "playlist length", offset);
        }

        items = read_le32(header + 16);
        if (items > UINT32_MAX - total) {
            return verify_error(ctx, "out of memory", 0);
        }

        total += items;
        offset += size;
    }

    check->item_ids = verify_alloc(ctx, total, sizeof(*check->item_ids));
    if (check->item_ids == NULL) {
        return verify_error(ctx, "out of memory", 0);
    }
    return 0;
}

static int verify_playlist_section(struct verify_context *ctx, const struct verify_section *section)
{
    const uint8_t *list = ctx->db + section->body;
    struct playlist_check check = {0};
    uint32_t count, offset, header_size;
    size_t saved = ctx->used;

    if (section->end - section->body < 12 || memcmp(list, "mhlp", 4)) {
        return verify_error(ctx, "playlist list header", section->body);
    }

    header_size = read_le32(list + 4);
    if (header_size > section->end - section->body) {
        return verify_error(ctx, "playlist header", section->body + header_size);
    }

    offset = section->body + header_size;
    count = read_le32(list + 8);
    if (allocate_item_ids(ctx, &check, offset, section->end, count) < 0) {
        return -1;
    }

    for (uint32_t index = 0; index < count; ++index) {
        if (verify_playlist(ctx, &check, offset, section->type) < 0) {
            return -1;
        }

        offset += read_le32(ctx->db + offset + 8);
    }
    if (check.masters != 1) {
        return verify_error(ctx, "master playlists", section->body);
    }
    if (ctx->expected_playlists >= 0 && check.managed != (uint32_t)ctx->expected_playlists) {
        return verify_error(ctx, "our playlist count", section->body);
    }
    if (verify_id_order(ctx, check.item_ids, check.items, "duplicate item id", section->body) < 0) {
        return -1;
    }

    ctx->used = saved;
    return 0;
}

int verify_playlists(struct verify_context *ctx)
{
    struct verify_section section;

    for (uint32_t offset = ctx->first_section; offset < ctx->length; offset = section.end) {
        if (verify_section_at(ctx, offset, &section) < 0) {
            return -1;
        }
        if ((section.type == 2 || section.type == 3) && verify_playlist_section(ctx, &section) < 0) {
            return -1;
        }
    }

    return 0;
}
