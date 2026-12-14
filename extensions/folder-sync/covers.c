/* SPDX-License-Identifier: GPL-3.0-only */
/* Append new images to the Classic ArtworkDB. Existing records and thumbnail
 * files remain valid if the subsequent music database swap fails. */
#include "libsync.h"
#include "covers.h"
#include "jpeg/tjpgd.h"
#ifdef __arm__
#include "osos-2.0.5.h"
#include "port.h"
#include "rv_libc.h"
#define snprintf rv_format
#else
#include <stdio.h>
#include <string.h>
#endif

enum { SIDE = 320, FORMATS = 4, WORK = 16384, MAX_COVERS = 4096, MAX_SIDE = 4096 };
enum { CACHE_LINE_BYTES = 32, RETRY_BYTES = 256 };
static const unsigned format[] = {1055, 1060, 1061, 1068};
static const unsigned side[] = {128, 320, 56, 128};

struct raster {
    int fd;
    int read_error;
    uint32_t position, end;
    unsigned width, height, left, top;
    uint32_t last_yield;
    uint16_t pixels[SIDE * SIDE];
    union {
        uint16_t edge[MAX_SIDE + 1];
        uint16_t small[128 * 128];
    };
    uint32_t pool[WORK / 4];
};

static void yield_if_due(struct raster *r)
{
#ifdef __arm__
    uint32_t now = Clock_GetMicroseconds();
    if (now - r->last_yield >= 32000) {
        Scheduler_YieldOrDelay(1);
        r->last_yield = Clock_GetMicroseconds();
    }
#else
    (void)r;
#endif
}

static size_t input(JDEC *jd, uint8_t *out, size_t count)
{
    struct raster *r = jd->device;
    if (count > r->end - r->position) count = r->end - r->position;
    if (out) {
        long got = ls_read(r->fd, out, count);
        if (got < 0 || (!got && count)) {
            r->read_error = 1;
            return 0;
        }
        count = got;
    } else if (ls_seek(r->fd, r->position + count) < 0) {
        r->read_error = 1;
        return 0;
    }
    r->position += count;
    return count;
}

static int output(JDEC *jd, void *bitmap, JRECT *rect)
{
    struct raster *r = jd->device;
    const uint8_t *src = bitmap;
    if (rect->bottom >= r->height || rect->right >= r->width) return 0;
    if (!rect->left) yield_if_due(r);
    for (unsigned y = rect->top; y <= rect->bottom; y++) {
        unsigned y0 = r->top + r->edge[y];
        unsigned y1 = r->top + r->edge[y + 1];
        for (unsigned x = rect->left; x <= rect->right; x++, src += 3) {
            unsigned x0 = r->left + r->edge[x];
            unsigned x1 = r->left + r->edge[x + 1];
            uint16_t color = ((src[0] >> 3) << 11) | ((src[1] >> 2) << 5) | (src[2] >> 3);
            for (unsigned row = y0; row < y1; row++)
                for (unsigned col = x0; col < x1; col++)
                    r->pixels[row * SIDE + col] = color;
        }
    }
    return 1;
}

static int decode(struct raster *r, const char *root, struct cover *cover)
{
    static char path[1024];
    if (!ls_path(path, sizeof path, root, cover->path)) return -1;
    r->fd = ls_open_r(path);
    if (r->fd < 0) return -1;
    r->position = cover->offset;
    r->end = cover->offset + cover->size;
    int ok = 0;
    JDEC jd = {0};
    r->read_error = ls_seek(r->fd, r->position) < 0;
    if (!r->read_error && jd_prepare(&jd, input, r->pool, WORK, r) == JDR_OK &&
        jd.width && jd.height && jd.width <= MAX_SIDE && jd.height <= MAX_SIDE) {
        unsigned scale = 0;
        /* At 1/8 TJpgDec can skip the inverse transform and full RGB conversion. */
        if (jd.width >= 1280 && jd.height >= 1280) {
            scale = 3;
        } else if (jd.width >= 640 && jd.height >= 640) {
            scale = 1;
        }
        r->width = jd.width >> scale;
        r->height = jd.height >> scale;
        unsigned span = r->width > r->height ? r->width : r->height;
        for (unsigned i = 0; i <= span; i++) r->edge[i] = i * SIDE / span;
        r->left = (SIDE - r->edge[r->width]) / 2;
        r->top = (SIDE - r->edge[r->height]) / 2;
        memset(r->pixels, 0, sizeof r->pixels);
        ok = jd_decomp(&jd, output, scale) == JDR_OK;
    }
    if (ls_close(r->fd) || r->read_error) return -1;
    return ok;
}

static uint32_t get(const uint8_t *p)
{
    uint32_t value;
    memcpy(&value, p, 4);
    return value;
}

static void put(uint8_t *p, uint32_t value) { memcpy(p, &value, 4); }

static void node(uint8_t *p, const char *type, uint32_t length, uint32_t extent)
{
    memset(p, 0, length);
    memcpy(p, type, 4);
    put(p + 4, length);
    put(p + 8, extent);
}

static uint32_t blank(uint8_t *db)
{
    uint32_t size = 132 + 3 * (96 + 92) + FORMATS * 124;
    node(db, "mhfd", 132, size);
    put(db + 16, 6);
    put(db + 20, 3);
    put(db + 28, 100);
    put(db + 48, 2);
    uint8_t *s = db + 132;
    for (int i = 1; i <= 3; i++, s += 188) {
        node(s, "mhsd", 96, 188 + (i == 3 ? FORMATS * 124 : 0));
        put(s + 12, i);
        const char *tags[] = {"mhli", "mhla", "mhlf"};
        node(s + 96, tags[i - 1], 92, i == 3 ? FORMATS : 0);
    }
    for (int i = 0; i < FORMATS; i++, s += 124) {
        node(s, "mhif", 124, 124);
        put(s + 16, format[i]);
        put(s + 20, side[i] * side[i] * 2);
    }
    return size;
}

struct layout {
    uint8_t *section, *list;
    uint32_t end, next;
    unsigned height[FORMATS];
};

/* Leave unfamiliar databases alone, including photo relationships and
 * thumbnail layouts other than the four Classic sizes. */
static int layout(uint8_t *db, uint32_t bytes, struct layout *out)
{
    if (bytes < 52 || memcmp(db, "mhfd", 4) || get(db + 8) != bytes || get(db + 20) != 3)
        return 0;
    unsigned seen = 0, formats = 0;
    out->next = get(db + 28);
    if (out->next < 100) out->next = 100;
    uint32_t p = get(db + 4);
    if (p < 52 || p > bytes) return 0;
    while (p < bytes) {
        uint8_t *s = db + p;
        if (bytes - p < 16 || memcmp(s, "mhsd", 4)) return 0;
        uint32_t h = get(s + 4), len = get(s + 8), kind = get(s + 12);
        if (len > bytes - p || h < 16 || h > len || len - h < 12 || kind < 1 || kind > 3)
            return 0;
        uint8_t *list = s + h;
        uint32_t start = get(list + 4), count = get(list + 8);
        if (start < 12 || start > len - h || seen & (1u << kind)) return 0;
        seen |= 1u << kind;
        if (kind == 1) {
            if (memcmp(list, "mhli", 4)) return 0;
            out->section = s;
            out->list = list;
            out->end = p + len;
        }
        if (kind == 2 && (count || memcmp(list, "mhla", 4))) return 0;
        if (kind == 3 && memcmp(list, "mhlf", 4)) return 0;
        uint32_t off = h + start;
        for (uint32_t j = 0; j < count; j++) {
            uint8_t *row = s + off;
            if (len - off < 24 || get(row + 8) < 24 || get(row + 8) > len - off) return 0;
            uint32_t id = get(row + 16);
            if (kind == 1) {
                if (memcmp(row, "mhii", 4) || id >= 0x7fffffff) return 0;
                if (id >= out->next) out->next = id + 1;
            } else {
                if (memcmp(row, "mhif", 4)) return 0;
                for (int i = 0; i < FORMATS; i++) {
                    if (id != format[i]) continue;
                    unsigned bytes = get(row + 20);
                    unsigned height = side[i];
                    /* Some Classic databases use a 56 by 55 small thumbnail. */
                    if (id == 1061 && bytes == 56 * 55 * 2) height = 55;
                    if ((formats & (1u << i)) || bytes != side[i] * height * 2) return 0;
                    out->height[i] = height;
                    formats |= 1u << i;
                }
            }
            off += get(row + 8);
        }
        if (off != len) return 0;
        p += len;
    }
    return seen == 14 && formats == 15 && out->next < 0x7fffffff - MAX_COVERS;
}

struct shard {
    char name[32];
    unsigned height;
    int fd;
};

static unsigned image(uint8_t *row, const struct cover *c, struct shard *files, unsigned index)
{
    node(row, "mhii", 152, 0);
    put(row + 12, FORMATS + 1);
    put(row + 16, c->id);
    memcpy(row + 20, c->owner + 0x70, 8);
    put(row + 48, c->size);
    uint8_t *p = row + 152;
    for (int i = 0; i < FORMATS; i++) {
        unsigned namesize = 2 * strlen(files[i].name);
        unsigned padding = (4 - namesize % 4) % 4;
        unsigned record = 36 + namesize + padding;
        unsigned size = side[i] * files[i].height * 2;
        node(p, "mhod", 24, 100 + record);
        put(p + 12, 2);
        p += 24;
        node(p, "mhni", 76, 76 + record);
        put(p + 12, 1);
        put(p + 16, format[i]);
        put(p + 20, index * size);
        put(p + 24, size);
        put(p + 32, files[i].height | (side[i] << 16));
        put(p + 40, size);
        p += 76;
        node(p, "mhod", record, record);
        put(p + 4, 24);
        put(p + 12, 3 | (padding << 24));
        put(p + 24, namesize);
        put(p + 28, 2);
        for (unsigned k = 0; k < namesize / 2; k++) p[36 + k * 2] = files[i].name[k];
        p += record;
    }
    node(p, "mhod", 120, 120);
    put(p + 4, 24);
    put(p + 12, 6);
    node(p + 24, "mhaf", 96, 60);
    unsigned bytes = p + 120 - row;
    put(row + 8, bytes);
    return bytes;
}

static int write_all(int fd, const uint8_t *data, uint32_t bytes);

static int write_pixels(struct raster *r, struct shard *files)
{
    for (int i = 0; i < FORMATS; i++) {
        unsigned width = side[i], height = files[i].height;
        const uint16_t *pixels = r->pixels;
        if (width != SIDE) {
            uint16_t column[128];
            for (unsigned x = 0; x < width; x++) column[x] = x * SIDE / width;
            for (unsigned y = 0; y < height; y++) {
                const uint16_t *src = pixels + y * SIDE / height * SIDE;
                for (unsigned x = 0; x < width; x++)
                    r->small[y * width + x] = src[column[x]];
            }
            pixels = r->small;
        }
        long bytes = width * height * 2;
        if (!write_all(files[i].fd, (const uint8_t *)pixels, bytes)) return 0;
        yield_if_due(r);
    }
    return 1;
}

static struct shard files[FORMATS];
static char path[1024], current[1024], staged[1024], backup[1024];
static char directory[sizeof path - sizeof files[0].name];

static int exists(const char *file)
{
    int fd = ls_open_r(file);
    if (fd < 0) return 0;
    ls_close(fd);
    return 1;
}

static int write_all(int fd, const uint8_t *data, uint32_t bytes)
{
    while (bytes) {
        long n = ls_write(fd, data, bytes > 0x40000 ? 0x40000 : bytes);
        if (n <= 0 || (uint32_t)n > bytes) return 0;
        bytes -= n;
        data += n;
    }
    return 1;
}

static int flush_artwork(void)
{
#ifdef __arm__
    int result = sync_flush();
    Scheduler_YieldOrDelay(1);
    return result;
#else
    return 0;
#endif
}

static const uint32_t fnv_basis = 2166136261u;

static uint32_t checksum(uint32_t hash, const uint8_t *data, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i++)
        hash = (hash ^ data[i]) * 16777619u;
    return hash;
}

/* OSOS read-ahead can leave a stale cache line on unaligned destinations. */
static uint8_t *aligned_buffer(void *storage)
{
    const uintptr_t mask = CACHE_LINE_BYTES - 1;
    return (uint8_t *)(((uintptr_t)storage + mask) & ~mask);
}

static const char *verify_staged(uint32_t expected, uint32_t size, struct raster *r, uint32_t chunk)
{
    /* Decoding is finished. Reuse the pixel storage with room for alignment. */
    _Static_assert(sizeof r->pixels >= WORK + CACHE_LINE_BYTES - 1, "artwork read buffer too small");
    uint8_t *buffer = aligned_buffer(r->pixels);

    int fd = ls_open_r(staged);
    if (fd < 0) {
        static char message[48];
        snprintf(message, sizeof message, "Artwork reopen failed (%d)", fd);
        return message;
    }
    const char *error = NULL;
    uint32_t actual = fnv_basis;
    if (ls_fsize(fd) != (long)size) error = "Artwork size mismatch";

    for (uint32_t off = 0; !error && off < size; off += chunk) {
        long n = size - off > chunk ? chunk : size - off;
        if (ls_read(fd, buffer, n) != n) {
            error = "Artwork readback failed";
            break;
        }
        actual = checksum(actual, buffer, n);
        if (off % WORK == 0) yield_if_due(r);
    }

    if (ls_close(fd)) return "Artwork close failed";
    if (!error && actual != expected) return "Artwork verification failed";
    return error;
}

static int move_file(const char *from, const char *to)
{
    if (!ls_rename(from, to)) return 1;
    flush_artwork();
    return !ls_rename(from, to);
}

static const char *publish(const uint8_t *db, uint32_t size, int replace, struct raster *r)
{
    /* Verify against the same pre-write image even if a retry is needed. */
    uint32_t expected = checksum(fnv_basis, db, size);
    ls_remove(staged);
    int fd = ls_open_w(staged);
    if (fd < 0) return "Cannot create artwork index";
    int written = write_all(fd, db, size);
    if (ls_close(fd) || !written) return "Artwork write failed";
    if (flush_artwork()) return "Artwork flush failed";
    const char *error = verify_staged(expected, size, r, WORK);
    if (error) {
        if (flush_artwork()) return "Artwork flush failed";
        /* Retry from the start with sub-sector reads, as in the codec cache. */
        error = verify_staged(expected, size, r, RETRY_BYTES);
        if (error) return error;
    }
    if (replace) {
        ls_remove(backup);
        if (!move_file(current, backup)) return "Artwork backup failed";
    }
    if (move_file(staged, current)) return NULL;
    if (replace && !move_file(backup, current)) return "Artwork restore failed";
    return "Artwork install failed";
}

static void shard_path(int i)
{
    snprintf(path, sizeof path, "%s/%s", directory, files[i].name + 1);
}

static int needs_cover(const struct cover *c)
{
    return !c->id && c->owner && c->size;
}

const char *write_covers(const struct ls_opts *options, struct cover *covers, void *memory, size_t capacity)
{
    const char *root = options->root;
    struct raster *r = memory;
    if (capacity < sizeof *r + 4096) return "Not enough artwork memory";
    if (strlen(root) > 900) return "Artwork path too long";
    r->last_yield = 0;
    int total = 0, processed = 0;
    for (struct cover *c = covers; c; c = c->next)
        if (needs_cover(c)) total++;
    if (!total) return NULL;
    if (options->art_progress) options->art_progress(0, total);
    if (!ls_path(directory, sizeof directory, root, "/iPod_Control/Artwork") ||
        !ls_path(current, sizeof current, directory, "/ArtworkDB") ||
        !ls_path(backup, sizeof backup, current, ".rfs-old") ||
        !ls_path(staged, sizeof staged, current, ".rfs-new"))
        return "Artwork path too long";
    if (!ls_art_directory(directory)) return "Artwork folder unavailable";

    uint8_t *db = aligned_buffer(r + 1);
    capacity -= (size_t)(db - (uint8_t *)memory);
    uint32_t size;
    int fd = ls_open_r(current);
    if (fd == LS_MISSING && exists(backup)) {
        if (!move_file(backup, current)) return "Artwork restore failed";
        fd = ls_open_r(current);
        if (fd < 0) return "Cannot reopen artwork index";
    }
    if (fd >= 0) {
        long bytes = ls_fsize(fd);
        int ok = bytes > 0 && (size_t)bytes < capacity && ls_read(fd, db, bytes) == bytes;
        ls_close(fd);
        if (bytes > 0 && (size_t)bytes >= capacity) return "Not enough artwork memory";
        if (!ok) return "Artwork index read failed";
        size = bytes;
    } else if (fd == LS_MISSING) {
        size = blank(db);
    } else return "Cannot open artwork index";
    struct layout info = {0};
    if (!layout(db, size, &info)) return "Unsupported artwork index";
    unsigned initial = info.next;
    unsigned number = initial;
    for (;;) {
        int i;
        for (i = 0; i < FORMATS; i++) {
            files[i].height = info.height[i];
            snprintf(files[i].name, sizeof files[i].name, ":F%u_%u.ithmb", format[i], number);
            shard_path(i);
            if (exists(path)) break;
        }
        if (i == FORMATS) break;
        if (++number - info.next > 256) return "Artwork file limit reached";
    }

    uint32_t tail = size - info.end;
    memmove(db + capacity - tail, db + info.end, tail);
    uint32_t added = 0;
    unsigned count = 0;
    int ok = 1, opened = 0, unreadable = 0;
    for (struct cover *c = covers; c && count < MAX_COVERS; c = c->next) {
        if (!needs_cover(c)) continue;
        if (size + added + 1152 > capacity) break;
        int decoded = decode(r, root, c);
        if (decoded < 0) {
            unreadable = 1;
            decoded = 0;
        }
        if (decoded && !opened) {
            for (int i = 0; i < FORMATS; i++) {
                shard_path(i);
                files[i].fd = ls_open_w(path);
                if (files[i].fd < 0) { ok = 0; break; }
                opened++;
            }
        }
        if (decoded) {
            if (!ok || !write_pixels(r, files)) { ok = 0; break; }
            c->id = info.next++;
            added += image(db + info.end + added, c, files, count++);
        }
        processed++;
        if (options->art_progress) options->art_progress(processed, total);
        yield_if_due(r);
    }

    for (int i = 0; i < opened; i++) {
        if (ls_close(files[i].fd)) ok = 0;
        shard_path(i);
        int check = ls_open_r(path);
        if (check < 0) { ok = 0; continue; }
        if (ls_fsize(check) != (long)(count * side[i] * files[i].height * 2)) ok = 0;
        ls_close(check);
    }
    const char *error = NULL;
    if (!ok) error = "Artwork thumbnail write failed";
    if (ok && count) {
        ls_status("Saving artwork");
        memmove(db + info.end + added, db + capacity - tail, tail);
        put(db + 8, size + added);
        put(db + 28, info.next);
        put(info.section + 8, get(info.section + 8) + added);
        put(info.list + 8, get(info.list + 8) + count);
        if (!layout(db, size + added, &info)) error = "Invalid artwork index";
        else error = publish(db, size + added, fd >= 0, r);
        if (!error) {
            if (flush_artwork()) return "Artwork flush failed";
            if (processed < total) return "Artwork batch incomplete";
        }
    }
    if (!error && processed < total) return "Not enough artwork memory";
    if (!error) return unreadable ? "Artwork read failed" : NULL;
    for (struct cover *c = covers; c; c = c->next)
        if (c->id >= initial && c->owner) c->id = 0;
    for (int i = 0; i < opened; i++) {
        shard_path(i);
        ls_remove(path);
    }
    return error;
}
