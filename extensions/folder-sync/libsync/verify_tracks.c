/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "verify.h"

struct track_strings {
    uint32_t titles;
    uint32_t locations;
    uint32_t last_type;
    uint32_t end;
};

static int compare_dbids(const void *left, const void *right)
{
    uint64_t first = *(const uint64_t *)left, second = *(const uint64_t *)right;
    return (first > second) - (first < second);
}

static int is_text_record(uint32_t type)
{
    return (type >= 1 && type <= 6) || type == 8 || type == 12 || type == 19 || type == 20 || type == 22;
}

static int verify_track_strings(const struct verify_context *ctx, uint32_t offset, uint32_t end,
                                uint32_t count, struct track_strings *strings)
{
    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t *record = ctx->db + offset;
        uint32_t size, type;

        if (end - offset < 40 || memcmp(record, "mhod", 4)) {
            return verify_error(ctx, "string record header", offset);
        }

        size = read_le32(record + 8);
        type = read_le32(record + 12);
        if (size < 24 || size > end - offset) {
            return verify_error(ctx, "string record length", offset);
        }
        if (is_text_record(type) && (size < 40 || read_le32(record + 28) > size - 40)) {
            return verify_error(ctx, "string length", offset);
        }

        strings->titles += type == 1;
        strings->locations += type == 2;
        strings->last_type = type;
        offset += size;
    }

    strings->end = offset;
    return 0;
}

static int verify_managed_track(struct verify_context *ctx, uint32_t offset,
                                const struct track_strings *strings)
{
    const uint8_t *track = ctx->db + offset;
    uint32_t header_size = read_le32(track + 4);
    int old_marker = ctx->require_marker && header_size >= LS_MARK + 16 &&
                     (memcmp(track + LS_MARK, "RFS1", 4) || read_le16(track + LS_MARK + 4) != LS_VER);

    if (strings->end != offset + read_le32(track + 8)) {
        return verify_error(ctx, "string records don't fill the entry", offset);
    }
    if (strings->titles != 1) {
        return verify_error(ctx, "title records", offset);
    }
    if (strings->locations != 1) {
        return verify_error(ctx, "location records", offset);
    }

    if (strings->last_type != 2 || old_marker) {
        if (ctx->legacy_allowed <= 0) {
            return verify_error(ctx, strings->last_type != 2 ? "location not last" : "entry marker", offset);
        }

        --ctx->legacy_allowed;
    }

    if (header_size < 0x124) {
        return verify_error(ctx, "FLAC entry header short", offset);
    }
    if (!ctx->album_count) {
        return verify_error(ctx, "FLAC entry without an album list", offset);
    }
    if (!contains_id(ctx->sorted_albums, ctx->album_count, read_le32(track + 0x120))) {
        return verify_error(ctx, "album id not in the album list", offset);
    }

    return 0;
}

static void mark_album_used(struct verify_context *ctx, uint32_t id)
{
    for (uint32_t index = 0; index < ctx->album_count; ++index) {
        if (ctx->album_ids[index] == id) {
            ctx->album_used[index] = 1;
            return;
        }
    }
}

static int verify_track(struct verify_context *ctx, uint32_t *cursor, uint32_t end, uint32_t index,
                        uint64_t *dbid)
{
    uint32_t offset = *cursor, header_size, size, id;
    const uint8_t *track = ctx->db + offset;
    struct track_strings strings = {0};

    if (end - offset < 0x30 || memcmp(track, "mhit", 4)) {
        return verify_error(ctx, "track header", offset);
    }

    header_size = read_le32(track + 4);
    size = read_le32(track + 8);
    if (header_size < 0x30 || size < header_size || size > end - offset) {
        return verify_error(ctx, "track length", offset);
    }

    id = read_le32(track + 16);
    if (!id) {
        return verify_error(ctx, "track id 0", offset);
    }
    if (index && id <= ctx->track_ids[index - 1]) {
        return verify_error(ctx, "track ids not ascending", offset);
    }

    ctx->track_ids[index] = id;
    ctx->sorted_tracks[index] = id;
    *dbid = header_size >= 0x78 ? read_le64(track + 0x70) : 0;
    if (verify_track_strings(ctx, offset + header_size, offset + size, read_le32(track + 12), &strings) < 0) {
        return -1;
    }
    if (is_ours(track, track + header_size, size - header_size, NULL) &&
        verify_managed_track(ctx, offset, &strings) < 0) {
        return -1;
    }
    if (header_size >= 0x124) {
        mark_album_used(ctx, read_le32(track + 0x120));
    }

    *cursor += size;
    return 0;
}

static int verify_track_list(struct verify_context *ctx, const struct verify_section *section)
{
    const uint8_t *list = ctx->db + section->body;
    uint32_t cursor, count, header_size;
    uint64_t *dbids;

    if (section->end - section->body < 12 || memcmp(list, "mhlt", 4)) {
        return verify_error(ctx, "track list header", section->body);
    }
    if (ctx->track_ids != NULL) {
        return verify_error(ctx, "two track lists", section->body);
    }

    header_size = read_le32(list + 4);
    if (header_size > section->end - section->body) {
        return verify_error(ctx, "track header", section->body + header_size);
    }

    cursor = section->body + header_size;
    count = read_le32(list + 8);
    ctx->track_count = count;
    ctx->track_ids = verify_alloc(ctx, count, sizeof(*ctx->track_ids));
    ctx->sorted_tracks = verify_alloc(ctx, count, sizeof(*ctx->sorted_tracks));
    dbids = verify_alloc(ctx, count, sizeof(*dbids));
    if (ctx->track_ids == NULL || ctx->sorted_tracks == NULL || dbids == NULL) {
        return verify_error(ctx, "out of memory", 0);
    }

    for (uint32_t index = 0; index < count; ++index) {
        if (verify_track(ctx, &cursor, section->end, index, &dbids[index]) < 0) {
            return -1;
        }
    }
    if (verify_id_order(ctx, ctx->sorted_tracks, count, "duplicate track id", section->body) < 0) {
        return -1;
    }

    ls_qsort(dbids, count, sizeof(*dbids), compare_dbids);

    for (uint32_t index = 1; index < count; ++index) {
        if (dbids[index] && dbids[index] == dbids[index - 1]) {
            return verify_error(ctx, "duplicate dbid", section->body);
        }
    }

    return 0;
}

int verify_tracks(struct verify_context *ctx)
{
    struct verify_section section;

    for (uint32_t offset = ctx->first_section; offset < ctx->length; offset = section.end) {
        if (verify_section_at(ctx, offset, &section) < 0) {
            return -1;
        }
        if (section.type == 1 && verify_track_list(ctx, &section) < 0) {
            return -1;
        }
    }
    if (ctx->track_ids == NULL) {
        return verify_error(ctx, "no track list", 0);
    }

    for (uint32_t index = 0; index < ctx->album_count; ++index) {
        if (!ctx->album_used[index]) {
            return verify_error(ctx, "album entry no track uses", index);
        }
    }

    return 0;
}
