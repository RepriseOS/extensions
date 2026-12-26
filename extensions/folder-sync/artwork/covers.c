/* SPDX-License-Identifier: GPL-3.0-only */

/* Append new images to the Classic ArtworkDB. Existing records and thumbnail
 * files remain valid if the subsequent music database swap fails. */
#include "internal.h"

const unsigned art_format[FORMATS] = {ArtworkFormatId_1055, ArtworkFormatId_1060, ArtworkFormatId_1061,
                                      ArtworkFormatId_1068};
const unsigned art_side[FORMATS] = {128, 320, 56, 128};
struct shard art_files[FORMATS];
char art_current[1024], art_staged[1024], art_backup[1024];
static char art_path[1024];
static char art_directory[sizeof(art_path) - sizeof(art_files[0].name)];

static int file_exists(const char *file)
{
    int fd = ls_open_known(file);

    if (fd < 0) {
        return fd == LS_MISSING ? 0 : -1;
    }
    return ls_close(fd) ? -1 : 1;
}

static void shard_path(int i)
{
    ART_FORMAT(art_path, sizeof(art_path), "%s/%s", art_directory, art_files[i].name + 1);
}

static int needs_cover(const struct cover *c)
{
    return !c->id && c->owner && c->size;
}

static int index_paths(const char *root)
{
    return strlen(root) <= 900 &&
           ls_path(art_directory, sizeof(art_directory), root, "/iPod_Control/Artwork") &&
           ls_path(art_current, sizeof(art_current), art_directory, "/ArtworkDB") &&
           ls_path(art_backup, sizeof(art_backup), art_current, ".rfs-old") &&
           ls_path(art_staged, sizeof(art_staged), art_current, ".rfs-new");
}

/* A power loss between index renames can leave no artwork work pending.
 * Validate the previous index before restoring it, even on an idle sync. */
const char *restore_covers(const char *root, void *memory, size_t capacity, uint32_t last_id)
{
    int present;
    long bytes;
    int valid;

    if (!index_paths(root)) {
        return "Artwork path too long";
    }

    present = file_exists(art_current);
    if (present > 0) {
        return NULL;
    }
    if (present < 0) {
        return "Cannot open artwork index";
    }
    if (capacity < WINDOW + ALIGNMENT) {
        return "Not enough artwork memory";
    }

    struct reader src = {.fd = ls_open_known(art_backup), .data = aligned_buffer(memory)};

    if (src.fd < 0) {
        return "Artwork index unavailable";
    }

    bytes = ls_fsize(src.fd);
    struct layout info = {0};

    src.size = bytes;
    valid = bytes > 0 && bytes <= INT32_MAX && artwork_layout(&src, &info) && info.next > last_id;
    if (ls_close(src.fd) || !valid) {
        return "Artwork backup invalid";
    }
    if (!move_index(art_backup, art_current) || flush_for_readback()) {
        return "Artwork restore failed";
    }

    ls_diagnostic("restored artwork index from backup");
    return NULL;
}

struct batch {
    struct cover *next;
    int total;
    int processed;
    int unreadable;
    int stopped;
};

static int open_shards(void)
{
    for (int i = 0; i < FORMATS; ++i) {
        if (!art_files[i].height) {
            continue;
        }

        shard_path(i);
        art_files[i].fd = ls_open_w(art_path);
        if (art_files[i].fd < 0) {
            return 0;
        }
    }

    return 1;
}

static const char *process_covers(const struct ls_opts *options, struct batch *batch, void *memory,
                                  size_t capacity, struct reader *src)
{
    const char *root = options->root;
    struct cover *covers = batch->next;
    struct raster *r = memory;
    unsigned initial;
    unsigned number;
    uint32_t added;
    unsigned count;
    int ok, opened;

    raster_init(r);
    if (!index_paths(root)) {
        return "Artwork path too long";
    }
    if (!ls_ensure_directory(art_directory)) {
        return "Artwork folder unavailable";
    }

    src->data = aligned_buffer((uint8_t *)memory + raster_size());
    src->fd = ls_open_known(art_current);
    if (src->fd == LS_MISSING && batch->processed) {
        return "Cannot reopen artwork index";
    }
    if (src->fd == LS_MISSING && file_exists(art_backup)) {
        const char *error = restore_covers(root, memory, capacity, 0);

        if (error != NULL) {
            return error;
        }

        src->fd = ls_open_known(art_current);
        if (src->fd < 0) {
            return "Cannot reopen artwork index";
        }
    }
    if (src->fd >= 0) {
        long bytes = ls_fsize(src->fd);

        if (bytes <= 0 || bytes > INT32_MAX - MAX_COVERS * 1152) {
            return "Artwork index size bad";
        }

        src->size = bytes;
    } else if (src->fd == LS_MISSING) {
        src->size = src->valid = empty_index(src->data);
    } else {
        return "Cannot open artwork index";
    }

    struct layout info = {0};

    if (!artwork_layout(src, &info)) {
        ls_diagnostic("artwork index bytes=%u images=%u next=%u", src->size, info.count, info.next);
        return "Unsupported artwork index";
    }

    initial = info.next;
    number = initial;

    for (;;) {
        int i;

        for (i = 0; i < FORMATS; ++i) {
            int present;

            art_files[i].height = info.height[i];
            art_files[i].fd = -1;
            if (!art_files[i].height) {
                continue;
            }
            ART_FORMAT(art_files[i].name, sizeof(art_files[i].name), ":F%u_%u.ithmb", art_format[i], number);
            shard_path(i);
            present = file_exists(art_path);
            if (present < 0) {
                return "Cannot check artwork file";
            }
            if (present) {
                break;
            }
        }
        if (i == FORMATS) {
            break;
        }
        if (++number - info.next > 256) {
            return "Artwork file limit reached";
        }
    }

    added = 0;
    count = 0;
    ok = 1;
    opened = 0;

    for (struct cover *c = covers; c != NULL && count < MAX_COVERS; c = c->next) {
        int decoded;

        batch->next = c->next;
        if (!needs_cover(c)) {
            continue;
        }

        if (options->stop && options->stop()) {
            batch->stopped = 1;
            break;
        }
        decoded = decode_cover(r, root, c);
        if (decoded <= 0) {
            ls_diagnostic("artwork %s | %s", decoded < 0 ? "read failed" : "unsupported or invalid image",
                          c->path);
        }
        if (!decoded && c->folder != NULL && c->folder->path != NULL) {
            /* Embedded pictures precede their folder in the linked list.
             * Transfer this slot if the folder image is not already queued. */
            ls_diagnostic("using folder cover | %s", c->folder->path);
            c->size = 0;
            if (c->folder->owner == NULL && !c->folder->id && c->folder->size) {
                c->folder->owner = c->owner;
                continue;
            }
        }
        if (decoded < 0) {
            batch->unreadable = 1;
            decoded = 0;
        }
        if (decoded && !opened) {
            ok = open_shards();
            opened = ok;
        }
        if (decoded) {
            if (!ok || !write_pixels(r, art_files)) {
                ok = 0;
                break;
            }
            c->id = info.next++;
            added += build_image_record(raster_row(r), c, art_files, count++);
        }
        ++batch->processed;
        if (options->art_progress != NULL) {
            options->art_progress(batch->processed, batch->total);
        }
        yield_if_due(r);
    }

    for (int i = 0; i < FORMATS; ++i) {
        int check;

        if (art_files[i].fd < 0) {
            continue;
        }
        if (ls_close(art_files[i].fd)) {
            ok = 0;
        }
        shard_path(i);
        check = ls_open_r(art_path);
        if (check < 0) {
            ok = 0;
            continue;
        }
        if (ls_fsize(check) != (long)(count * art_side[i] * art_files[i].height * 2)) {
            ok = 0;
        }
        ls_close(check);
    }

    const char *error = NULL;

    if (!ok) {
        error = "Artwork thumbnail write failed";
    }
    if (ok && count) {
        ls_status(LS_SAVING_ARTWORK);
        error = publish_index(src, &info, covers, initial, added, r);
        if (error == NULL && flush_for_readback()) {
            return "Artwork flush failed";
        }
    }
    if (error == NULL) {
        return NULL;
    }

    for (struct cover *c = covers; c != NULL; c = c->next) {
        if (c->id >= initial && c->owner != NULL) {
            c->id = 0;
        }
    }

    for (int i = 0; i < FORMATS; ++i) {
        if (art_files[i].fd < 0) {
            continue;
        }

        shard_path(i);
        ls_remove(art_path);
    }
    return error;
}

const char *write_covers(const struct ls_opts *options, struct cover *covers, void *memory, size_t capacity)
{
    struct batch batch = {.next = covers};

    for (struct cover *c = covers; c != NULL; c = c->next) {
        if (needs_cover(c)) {
            ++batch.total;
        }
    }
    if (!batch.total) {
        return NULL;
    }
    if (capacity < raster_size() + WINDOW + ALIGNMENT) {
        return "Not enough artwork memory";
    }
    if (strlen(options->root) > 900) {
        return "Artwork path too long";
    }
    if (options->art_progress != NULL) {
        options->art_progress(0, batch.total);
    }

    /* Each shard has its own offsets. Reopen the verified index before
     * appending the next shard, retaining IDs from completed batches. */
    while (batch.processed < batch.total) {
        struct reader src = {.fd = -1};
        const char *error = process_covers(options, &batch, memory, capacity, &src);

        if (src.fd >= 0) {
            ls_close(src.fd);
        }
        if (error != NULL) {
            return error;
        }
        if (batch.stopped) {
            return "Artwork continues with the next sync";
        }
        if (batch.next == NULL) {
            break;
        }
    }

    return batch.unreadable ? "Artwork read failed" : NULL;
}
