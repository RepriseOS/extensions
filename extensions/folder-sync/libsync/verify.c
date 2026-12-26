/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "verify.h"

int verify_error(const struct verify_context *ctx, const char *reason, uint32_t offset)
{
    LS_FORMAT(ctx->message, ctx->message_size, "verify: %s at 0x%x", reason, (unsigned)offset);
    return -1;
}

void *verify_alloc(struct verify_context *ctx, uint32_t count, size_t width)
{
    size_t bytes;
    void *memory;

    /* Keep a spare slot so even an empty list has a distinct address. */
    if (count >= (SIZE_MAX - 7) / width) {
        return NULL;
    }

    bytes = (((size_t)count + 1) * width + 7) & ~(size_t)7;
    if (bytes > ctx->capacity - ctx->used) {
        return NULL;
    }

    memory = ctx->workspace + ctx->used;
    ctx->used += bytes;
    return memory;
}

static int compare_ids(const void *left, const void *right)
{
    uint32_t first = *(const uint32_t *)left, second = *(const uint32_t *)right;
    return (first > second) - (first < second);
}

int verify_id_order(const struct verify_context *ctx, uint32_t *ids, uint32_t count, const char *error,
                    uint32_t offset)
{
    ls_qsort(ids, count, sizeof(*ids), compare_ids);

    for (uint32_t index = 1; index < count; ++index) {
        if (ids[index] == ids[index - 1]) {
            return verify_error(ctx, error, offset);
        }
    }

    return 0;
}

/* The index of `target`, or `count`. */
uint32_t find_id(const uint32_t *ids, uint32_t count, uint32_t target)
{
    uint32_t low = 0, high = count;

    while (low < high) {
        uint32_t middle = low + (high - low) / 2;

        if (ids[middle] < target) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    return low < count && ids[low] == target ? low : count;
}

int contains_id(const uint32_t *ids, uint32_t count, uint32_t target)
{
    return find_id(ids, count, target) < count;
}

static int verify_header(struct verify_context *ctx)
{
    const uint8_t *db = ctx->db;
    uint8_t signature[20];

    if (ctx->length < 0x100 || memcmp(db, "mhbd", 4)) {
        return verify_error(ctx, "no mhbd header", 0);
    }

    ctx->first_section = read_le32(db + 4);
    if (ctx->first_section < 0x6c || ctx->first_section > ctx->length || read_le32(db + 8) != ctx->length) {
        return verify_error(ctx, "header length", 4);
    }
    if (read_le16(db + 0x30) != 1) {
        return verify_error(ctx, "header +0x30", 0x30);
    }
    if (ctx->fwid != NULL) {
        ls_hash58(ctx->fwid, db, ctx->length, signature);
        if (memcmp(signature, db + 0x58, sizeof(signature))) {
            return verify_error(ctx, "signature", 0x58);
        }
    }

    return 0;
}

int verify_section_at(const struct verify_context *ctx, uint32_t offset, struct verify_section *section)
{
    const uint8_t *header = ctx->db + offset;
    uint32_t header_size, size;

    if (ctx->length - offset < 16 || memcmp(header, "mhsd", 4)) {
        return verify_error(ctx, "section header", offset);
    }

    header_size = read_le32(header + 4);
    size = read_le32(header + 8);
    if (header_size < 16 || size < header_size || size > ctx->length - offset) {
        return verify_error(ctx, "section length", offset);
    }

    section->type = read_le32(header + 12);
    section->body = offset + header_size;
    section->end = offset + size;
    return 0;
}

static int verify_album_list(struct verify_context *ctx, const struct verify_section *section)
{
    const uint8_t *list = ctx->db + section->body;
    uint32_t offset, header_size, count;

    if (section->end - section->body < 12 || memcmp(list, "mhla", 4)) {
        return verify_error(ctx, "album list header", section->body);
    }
    if (ctx->sorted_albums != NULL) {
        return verify_error(ctx, "two album lists", section->body);
    }

    header_size = read_le32(list + 4);
    if (header_size > section->end - section->body) {
        return verify_error(ctx, "album header", section->body + header_size);
    }

    offset = section->body + header_size;
    count = read_le32(list + 8);
    ctx->sorted_albums = verify_alloc(ctx, count, sizeof(*ctx->sorted_albums));
    ctx->album_used = verify_alloc(ctx, count, sizeof(*ctx->album_used));
    if (ctx->sorted_albums == NULL || ctx->album_used == NULL) {
        return verify_error(ctx, "out of memory", 0);
    }

    ctx->album_count = count;
    memset(ctx->album_used, 0, count);

    for (uint32_t index = 0; index < count; ++index) {
        const uint8_t *album = ctx->db + offset;
        uint32_t size, id;

        if (section->end - offset < 32 || memcmp(album, "mhia", 4)) {
            return verify_error(ctx, "album header", offset);
        }

        header_size = read_le32(album + 4);
        size = read_le32(album + 8);
        if (header_size < 32 || size < header_size || size > section->end - offset) {
            return verify_error(ctx, "album length", offset);
        }

        id = read_le32(album + 16);
        if (!id) {
            return verify_error(ctx, "album id 0", offset);
        }

        ctx->sorted_albums[index] = id;
        offset += size;
    }
    return verify_id_order(ctx, ctx->sorted_albums, count, "duplicate album id", section->body);
}

static int verify_albums(struct verify_context *ctx)
{
    struct verify_section section;

    for (uint32_t offset = ctx->first_section; offset < ctx->length; offset = section.end) {
        if (verify_section_at(ctx, offset, &section) < 0) {
            return -1;
        }
        if (section.type == 4 && verify_album_list(ctx, &section) < 0) {
            return -1;
        }
    }

    return 0;
}

int ls_verify(const uint8_t *db, uint32_t len, const uint8_t fwid[8], int marker, int legacy_ok, int npl,
              void *mem, size_t memsz, char *msg, size_t msgsz)
{
    struct verify_context ctx = {
        .db = db,
        .length = len,
        .fwid = fwid,
        .require_marker = marker,
        .legacy_allowed = legacy_ok,
        .expected_playlists = npl,
        .workspace = mem,
        .capacity = memsz,
        .message = msg,
        .message_size = msgsz,
    };

    if (verify_header(&ctx) < 0) {
        return -1;
    }
    if (verify_albums(&ctx) < 0) {
        return -1;
    }
    if (verify_tracks(&ctx) < 0) {
        return -1;
    }

    return verify_playlists(&ctx);
}
