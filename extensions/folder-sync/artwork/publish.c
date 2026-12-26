/* SPDX-License-Identifier: GPL-3.0-only */

#include "internal.h"

int write_art_bytes(int fd, const uint8_t *data, uint32_t bytes)
{
    while (bytes) {
        long n = ls_write(fd, data, bytes > 0x40000 ? 0x40000 : bytes);

        if (n <= 0 || (uint32_t)n > bytes) {
            return 0;
        }

        bytes -= n;
        data += n;
    }
    return 1;
}

static const uint32_t fnv_basis = 2166136261u;

static uint32_t checksum(uint32_t hash, const uint8_t *data, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; ++i) {
        hash = (hash ^ data[i]) * 16777619u;
    }
    return hash;
}

static const char *verify_staged(uint32_t expected, uint32_t size, struct raster *r, uint32_t chunk)
{
    uint8_t *buffer = raster_buffer(r);

    int fd = ls_open_r(art_staged);
    const char *error;
    uint32_t actual;

    if (fd < 0) {
        static char message[48];
        ART_FORMAT(message, sizeof(message), "Artwork reopen failed (%d)", fd);
        return message;
    }

    error = NULL;
    actual = fnv_basis;
    if (ls_fsize(fd) != (long)size) {
        error = "Artwork size mismatch";
    }

    for (uint32_t off = 0; error == NULL && off < size; off += chunk) {
        long n = size - off > chunk ? chunk : size - off;

        if (ls_read(fd, buffer, n) != n) {
            error = "Artwork readback failed";
            break;
        }

        actual = checksum(actual, buffer, n);
        if (off % WINDOW == 0) {
            yield_if_due(r);
        }
    }

    if (ls_close(fd)) {
        return "Artwork close failed";
    }
    if (error == NULL && actual != expected) {
        return "Artwork verification failed";
    }

    return error;
}

int move_index(const char *from, const char *to)
{
    if (!ls_rename(from, to)) {
        return 1;
    }

    flush_for_readback();
    return !ls_rename(from, to);
}

struct output_index {
    int fd;
    uint32_t hash;
    uint32_t used;
    uint8_t *buffer;
};

static int append(struct output_index *out, const uint8_t *data, uint32_t size)
{
    out->hash = checksum(out->hash, data, size);

    while (size) {
        uint32_t n = WINDOW - out->used;

        if (n > size) {
            n = size;
        }
        memcpy(out->buffer + out->used, data, n);
        data += n;
        size -= n;
        out->used += n;
        if (out->used == WINDOW) {
            if (!write_art_bytes(out->fd, out->buffer, WINDOW)) {
                return 0;
            }
            out->used = 0;
        }
    }

    return 1;
}

static int copy_range(struct output_index *out, struct reader *src, uint32_t pos, uint32_t end)
{
    while (pos < end) {
        const uint8_t *data = window_at(src, pos, 1);
        uint32_t next;

        if (data == NULL) {
            return 0;
        }

        next = src->base + src->valid;
        if (next > end) {
            next = end;
        }
        if (!append(out, data, next - pos)) {
            return 0;
        }

        pos = next;
    }
    return 1;
}

static int write_index(struct output_index *out, struct reader *src, const struct layout *info,
                       struct cover *covers, uint32_t initial, uint32_t added, struct raster *r)
{
    uint32_t count = info->next - initial;
    const uint32_t offsets[] = {8, 28, info->section + 8, info->list + 8};
    const uint32_t values[] = {src->size + added, info->next, info->length + added, info->count + count};
    uint32_t pos = 0;
    uint8_t *row;
    uint32_t index;

    for (unsigned i = 0; i < 4; ++i) {
        if (!copy_range(out, src, pos, offsets[i]) || !append(out, (const uint8_t *)&values[i], 4)) {
            return 0;
        }

        pos = offsets[i] + 4;
    }
    if (!copy_range(out, src, pos, info->end)) {
        return 0;
    }

    row = raster_row(r);
    index = 0;

    for (struct cover *c = covers; c != NULL; c = c->next) {
        unsigned length;

        if (c->owner == NULL || c->id < initial) {
            continue;
        }
        if (c->id != initial + index) {
            return 0;
        }

        length = build_image_record(row, c, art_files, index++);
        if (!append(out, row, length)) {
            return 0;
        }

        yield_if_due(r);
    }
    return index == count && copy_range(out, src, info->end, src->size) &&
           write_art_bytes(out->fd, out->buffer, out->used);
}

const char *publish_index(struct reader *src, const struct layout *info, struct cover *covers,
                          uint32_t initial, uint32_t added, struct raster *r)
{
    uint32_t size = src->size + added;
    int replace = src->fd >= 0;
    int fd;
    int written;
    uint32_t expected;
    const char *error;

    ls_remove(art_staged);
    fd = ls_open_w(art_staged);
    if (fd < 0) {
        return "Cannot create artwork index";
    }

    struct output_index out = {fd, fnv_basis, 0, raster_buffer(r)};

    written = write_index(&out, src, info, covers, initial, added, r);
    if (replace) {
        if (ls_close(src->fd)) {
            written = 0;
        }
        src->fd = -1;
    }
    if (ls_close(fd) || !written) {
        return "Artwork write failed";
    }

    expected = out.hash;
    if (flush_for_readback()) {
        return "Artwork flush failed";
    }

    error = verify_staged(expected, size, r, WINDOW);
    if (error != NULL) {
        if (flush_for_readback()) {
            return "Artwork flush failed";
        }

        /* Retry from the start with sub-sector reads, as in the codec cache. */
        error = verify_staged(expected, size, r, RETRY_BYTES);
        if (error != NULL) {
            return error;
        }
    }
    if (replace) {
        ls_remove(art_backup);
        if (!move_index(art_current, art_backup)) {
            return "Artwork backup failed";
        }
    }
    if (move_index(art_staged, art_current)) {
        return NULL;
    }
    if (replace && !move_index(art_backup, art_current)) {
        return "Artwork restore failed";
    }

    return "Artwork install failed";
}
