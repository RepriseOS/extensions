/* SPDX-License-Identifier: GPL-3.0-only */
/* Append new images to the Classic ArtworkDB. Existing records and thumbnail
 * files remain valid if the subsequent music database swap fails. */
#include "libsync.h"
#include "reader.h"
#include "covers.h"
#include "jpeg/tjpgd.h"
#include "osos-2.0.5.h"
#ifdef __arm__
#include "rv_libc.h"
#define snprintf rv_format
#else
#include <stdio.h>
#include <string.h>
#endif

/* The host tests build with small batches. */
#ifndef COVER_BATCH
#define COVER_BATCH 4096
#endif

enum {
    SIDE = 320,
    FORMATS = 4,
    WORK = 16384,
    MAX_COVERS = COVER_BATCH,
    MAX_SIDE = 8192,
    STRIDE = MAX_SIDE / 8
};
static const unsigned format[] = {ArtworkFormatId_1055, ArtworkFormatId_1060,
                                  ArtworkFormatId_1061, ArtworkFormatId_1068};
static const unsigned side[] = {128, 320, 56, 128};

#include "png.h"

struct sample {
    uint16_t index, weight;
};

struct raster {
    int fd;
    int read_error;
    uint32_t position, end;
    unsigned width, height, left, top, cols, rows, next;
    struct sample x[SIDE], y[SIDE];
    uint32_t last_yield;
    uint16_t pixels[SIDE * SIDE];
    union {
        struct png png;
        uint8_t lines[17][STRIDE * 3];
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

static void samples(struct sample *map, unsigned in, unsigned out)
{
    for (unsigned i = 0; i < out; i++) {
        unsigned center = (2 * i + 1) * in * 128 / out;
        unsigned at = center < 128 ? 0 : center - 128;
        if (at >= (in - 1) * 256)
            at = (in - 1) * 256;
        map[i] = (struct sample){at >> 8, at & 255};
    }
}

static void prepare(struct raster *r, unsigned width, unsigned height)
{
    unsigned span = width > height ? width : height;
    r->width = width;
    r->height = height;
    r->cols = (width * SIDE + span / 2) / span;
    r->rows = (height * SIDE + span / 2) / span;
    r->left = (SIDE - r->cols) / 2;
    r->top = (SIDE - r->rows) / 2;
    r->next = 0;
    samples(r->x, width, r->cols);
    samples(r->y, height, r->rows);
    memset(r->pixels, 0, sizeof r->pixels);
}

static unsigned blend(unsigned a, unsigned b, unsigned weight)
{
    return (a * (256 - weight) + b * weight + 128) >> 8;
}

static void resize_row(struct raster *r, const uint8_t *a, const uint8_t *b)
{
    uint16_t *dst = r->pixels + (r->top + r->next) * SIDE + r->left;
    unsigned wy = r->y[r->next++].weight;
    if (r->width == r->cols && !wy) {
        for (unsigned x = 0; x < r->cols; x++, a += 3)
            dst[x] = ((a[0] >> 3) << 11) | ((a[1] >> 2) << 5) | (a[2] >> 3);
        return;
    }
    for (unsigned x = 0; x < r->cols; x++) {
        unsigned i = 3 * r->x[x].index, wx = r->x[x].weight;
        unsigned j = wx ? i + 3 : i;
        unsigned rgb[3];
        for (unsigned k = 0; k < 3; k++)
            rgb[k] =
                blend(blend(a[i + k], a[j + k], wx), blend(b[i + k], b[j + k], wx), wy);
        dst[x] = ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
    }
}

/* JPEG arrives in tiles. Retain the last row of each strip for interpolation. */
static int output(JDEC *jd, void *bitmap, JRECT *rect)
{
    struct raster *r = jd->device;
    const uint8_t *src = bitmap;
    if (rect->bottom >= r->height || rect->right >= r->width) return 0;
    if (!rect->left) yield_if_due(r);
    unsigned bytes = 3 * (rect->right - rect->left + 1);
    for (unsigned y = rect->top; y <= rect->bottom; y++) {
        memcpy(r->lines[1 + y - rect->top] + 3 * rect->left, src, bytes);
        src += bytes;
    }
    if (rect->right + 1u != r->width)
        return 1;
    while (r->next < r->rows) {
        struct sample y = r->y[r->next];
        unsigned last = y.index + (y.weight != 0);
        if (last > rect->bottom)
            break;
        resize_row(r, r->lines[1 + y.index - rect->top],
                   r->lines[1 + last - rect->top]);
    }
    memcpy(r->lines[0], r->lines[1 + rect->bottom - rect->top], 3 * r->width);
    return 1;
}

#include "png.inc"

static int decode(struct raster *r, const char *root, struct cover *cover)
{
    static char path[1024];
    if (!ls_path(path, sizeof path, root, cover->path)) return -1;
    if (cover->offset > INT32_MAX || cover->size > INT32_MAX - cover->offset)
        return 0;
    r->fd = ls_open_r(path);
    if (r->fd < 0) return -1;
    r->position = cover->offset;
    r->end = cover->offset + cover->size;
    int ok = 0;
    JDEC jd = {0};
    jd.device = r;
    uint8_t magic[8] = {0};
    r->read_error = ls_seek(r->fd, r->position) < 0;
    if (!r->read_error && input(&jd, magic, 8) == 8 &&
        !memcmp(magic, "\x89PNG\r\n\x1a\n", 8)) {
        ok = decode_png(r, &jd);
    } else if (!r->read_error && magic[0] == 0xff && magic[1] == 0xd8) {
        r->position = cover->offset;
        r->read_error = ls_seek(r->fd, r->position) < 0;
        if (!r->read_error && jd_prepare(&jd, input, r->pool, WORK, r) == JDR_OK &&
            jd.width && jd.height && jd.width <= MAX_SIDE && jd.height <= MAX_SIDE) {
            unsigned span = jd.width > jd.height ? jd.width : jd.height;
            unsigned scale = 0;
            while (scale < 3 && (span >> (scale + 1)) >= SIDE)
                scale++;
            if (jd.progressive)
                scale = 3;
            if ((jd.width >> scale) && (jd.height >> scale)) {
                prepare(r, jd.width >> scale, jd.height >> scale);
                ok = jd_decomp(&jd, output, scale) == JDR_OK && r->next == r->rows;
            }
        }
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
    uint32_t section, list, length, count, end, next;
    unsigned height[FORMATS];
};

/* Preserve unknown formats. Only append when the Classic full-size
 * thumbnail and a smaller rendition are both available. */
static int layout(struct reader *src, struct layout *out)
{
    uint32_t bytes = src->size;
    const uint8_t *db = window_at(src, 0, 52);
    if (!db || memcmp(db, "mhfd", 4) || get(db + 8) != bytes || get(db + 20) != 3)
        return 0;
    unsigned seen = 0, formats = 0;
    out->next = get(db + 28);
    if (out->next < 100) out->next = 100;
    uint32_t p = get(db + 4);
    if (p < 52 || p > bytes) return 0;
    while (p < bytes) {
        const uint8_t *s = window_at(src, p, 16);
        if (!s || memcmp(s, "mhsd", 4))
            return 0;
        uint32_t h = get(s + 4), len = get(s + 8), kind = get(s + 12);
        if (len > bytes - p || h < 16 || h > len || len - h < 12 || kind < 1 || kind > 3)
            return 0;
        const uint8_t *list = window_at(src, p + h, 12);
        if (!list)
            return 0;
        uint32_t start = get(list + 4), count = get(list + 8);
        if (start < 12 || start > len - h || seen & (1u << kind)) return 0;
        seen |= 1u << kind;
        if (kind == 1) {
            if (memcmp(list, "mhli", 4)) return 0;
            out->section = p;
            out->length = len;
            out->list = p + h;
            out->count = count;
            out->end = p + len;
        }
        if (kind == 2 && (count || memcmp(list, "mhla", 4))) return 0;
        if (kind == 3 && memcmp(list, "mhlf", 4)) return 0;
        uint32_t off = h + start;
        for (uint32_t j = 0; j < count; j++) {
            const uint8_t *row = window_at(src, p + off, 24);
            if (!row || len - off < 24 || get(row + 8) < 24 || get(row + 8) > len - off)
                return 0;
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
                    if (id == ArtworkFormatId_1061 && bytes == 56 * 55 * 2) height = 55;
                    if ((formats & (1u << i)) || bytes != side[i] * height * 2) {
                        ls_diagnostic("artwork format=%u bytes=%u duplicate=%u", id, bytes, (formats >> i) & 1);
                        return 0;
                    }
                    out->height[i] = height;
                    formats |= 1u << i;
                }
            }
            off += get(row + 8);
        }
        if (off != len) return 0;
        p += len;
    }
    if (formats != 15) ls_diagnostic("artwork sections=%u classic_formats=%u", seen, formats);
    return seen == 14 && (formats & 2) && (formats & 13) && out->next < 0x7fffffff - MAX_COVERS;
}

struct shard {
    char name[32];
    unsigned height;
    int fd;
};

static unsigned image(uint8_t *row, const struct cover *c, struct shard *files, unsigned index)
{
    node(row, "mhii", 152, 0);
    unsigned children = 1;
    put(row + 16, c->id);
    memcpy(row + 20, c->owner, 8);
    put(row + 48, c->size);
    uint8_t *p = row + 152;
    for (int i = 0; i < FORMATS; i++) {
        if (!files[i].height) continue;
        children++;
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
    put(row + 12, children);
    put(row + 8, bytes);
    return bytes;
}

static int write_all(int fd, const uint8_t *data, uint32_t bytes);

static int write_pixels(struct raster *r, struct shard *files)
{
    /* The two 128px formats share the same pixels. */
    static const unsigned order[FORMATS] = {0, 3, 1, 2};
    for (int index = 0; index < FORMATS; index++) {
        unsigned i = order[index], width = side[i], height = files[i].height;
        if (!height) continue;
        const uint16_t *pixels = r->pixels;
        if (i == 3 && files[0].height)
            pixels = r->small;
        else if (width != SIDE) {
            for (unsigned y = 0; y < height; y++) {
                unsigned y0 = y * SIDE / height, y1 = (y + 1) * SIDE / height;
                for (unsigned x = 0; x < width; x++) {
                    unsigned x0 = x * SIDE / width, x1 = (x + 1) * SIDE / width;
                    unsigned red = 0, green = 0, blue = 0;
                    for (unsigned j = y0; j < y1; j++) {
                        for (unsigned k = x0; k < x1; k++) {
                            uint16_t color = pixels[j * SIDE + k];
                            red += color >> 11;
                            green += (color >> 5) & 63;
                            blue += color & 31;
                        }
                    }
                    unsigned n = (x1 - x0) * (y1 - y0);
                    r->small[y * width + x] = ((red + n / 2) / n << 11) |
                                              ((green + n / 2) / n << 5) |
                                              ((blue + n / 2) / n);
                }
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

static const uint32_t fnv_basis = 2166136261u;

static uint32_t checksum(uint32_t hash, const uint8_t *data, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i++)
        hash = (hash ^ data[i]) * 16777619u;
    return hash;
}

static const char *verify_staged(uint32_t expected, uint32_t size, struct raster *r, uint32_t chunk)
{
    /* Decoding is finished. Reuse the pixel storage with room for alignment. */
    _Static_assert(sizeof r->pixels >= WINDOW + ALIGNMENT - 1,
                   "artwork read buffer too small");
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
        if (off % WINDOW == 0)
            yield_if_due(r);
    }

    if (ls_close(fd)) return "Artwork close failed";
    if (!error && actual != expected) return "Artwork verification failed";
    return error;
}

static int move_file(const char *from, const char *to)
{
    if (!ls_rename(from, to)) return 1;
    flush_for_readback();
    return !ls_rename(from, to);
}

struct output_index {
    int fd;
    uint32_t hash, used;
    uint8_t *buffer;
};

static int append(struct output_index *out, const uint8_t *data, uint32_t size)
{
    out->hash = checksum(out->hash, data, size);
    while (size) {
        uint32_t n = WINDOW - out->used;
        if (n > size)
            n = size;
        memcpy(out->buffer + out->used, data, n);
        data += n;
        size -= n;
        out->used += n;
        if (out->used == WINDOW) {
            if (!write_all(out->fd, out->buffer, WINDOW))
                return 0;
            out->used = 0;
        }
    }
    return 1;
}

static int copy_range(struct output_index *out, struct reader *src, uint32_t pos,
                      uint32_t end)
{
    while (pos < end) {
        const uint8_t *data = window_at(src, pos, 1);
        if (!data)
            return 0;
        uint32_t next = src->base + src->valid;
        if (next > end)
            next = end;
        if (!append(out, data, next - pos))
            return 0;
        pos = next;
    }
    return 1;
}

static int write_index(struct output_index *out, struct reader *src,
                       const struct layout *info, struct cover *covers,
                       uint32_t initial, uint32_t added, struct raster *r)
{
    uint32_t count = info->next - initial;
    const uint32_t offsets[] = {8, 28, info->section + 8, info->list + 8};
    const uint32_t values[] = {src->size + added, info->next, info->length + added,
                               info->count + count};
    uint32_t pos = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (!copy_range(out, src, pos, offsets[i]) ||
            !append(out, (const uint8_t *)&values[i], 4))
            return 0;
        pos = offsets[i] + 4;
    }
    if (!copy_range(out, src, pos, info->end))
        return 0;
    uint8_t *row = (uint8_t *)r->small;
    uint32_t index = 0;
    for (struct cover *c = covers; c; c = c->next) {
        if (!c->owner || c->id < initial)
            continue;
        if (c->id != initial + index)
            return 0;
        unsigned length = image(row, c, files, index++);
        if (!append(out, row, length))
            return 0;
        yield_if_due(r);
    }
    return index == count && copy_range(out, src, info->end, src->size) &&
           write_all(out->fd, out->buffer, out->used);
}

static const char *publish(struct reader *src, const struct layout *info,
                           struct cover *covers, uint32_t initial, uint32_t added,
                           struct raster *r)
{
    uint32_t size = src->size + added;
    int replace = src->fd >= 0;
    ls_remove(staged);
    int fd = ls_open_w(staged);
    if (fd < 0) return "Cannot create artwork index";
    struct output_index out = {fd, fnv_basis, 0, aligned_buffer(r->pixels)};
    int written = write_index(&out, src, info, covers, initial, added, r);
    if (replace) {
        if (ls_close(src->fd))
            written = 0;
        src->fd = -1;
    }
    if (ls_close(fd) || !written) return "Artwork write failed";
    uint32_t expected = out.hash;
    if (flush_for_readback())
        return "Artwork flush failed";
    const char *error = verify_staged(expected, size, r, WINDOW);
    if (error) {
        if (flush_for_readback())
            return "Artwork flush failed";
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

/* Where write_covers is in the list. Each cover is tried once. */
struct art_run {
    struct cover *next;
    int total, processed, unreadable, stopped;
};

/* Writes up to MAX_COVERS covers and installs an index that lists them. */
static const char *process_covers(const struct ls_opts *options, struct cover *covers,
                                  void *memory, size_t capacity, struct reader *src,
                                  struct art_run *run)
{
    const char *root = options->root;
    struct raster *r = memory;
    if (capacity < sizeof *r + WINDOW + ALIGNMENT)
        return "Not enough artwork memory";
    if (strlen(root) > 900) return "Artwork path too long";
    r->last_yield = 0;
    if (!ls_path(directory, sizeof directory, root, "/iPod_Control/Artwork") ||
        !ls_path(current, sizeof current, directory, "/ArtworkDB") ||
        !ls_path(backup, sizeof backup, current, ".rfs-old") ||
        !ls_path(staged, sizeof staged, current, ".rfs-new"))
        return "Artwork path too long";
    if (!ls_ensure_directory(directory)) return "Artwork folder unavailable";

    src->data = aligned_buffer(r + 1);
    src->fd = ls_open_known(current);
    int saved = src->fd == LS_MISSING ? ls_open_known(backup) : LS_MISSING;
    if (saved >= 0)
        ls_close(saved);
    else if (saved != LS_MISSING)
        return "Cannot open artwork backup";
    if (saved >= 0) {
        if (!move_file(backup, current)) return "Artwork restore failed";
        src->fd = ls_open_r(current);
        if (src->fd < 0)
            return "Cannot reopen artwork index";
    }
    if (src->fd >= 0) {
        long bytes = ls_fsize(src->fd);
        if (bytes <= 0 || bytes > INT32_MAX - MAX_COVERS * 1152)
            return "Artwork index size bad";
        src->size = bytes;
    } else if (src->fd == LS_MISSING) {
        src->size = src->valid = blank(src->data);
    } else
        return "Cannot open artwork index";
    struct layout info = {0};
    if (!layout(src, &info)) {
        ls_diagnostic("artwork index bytes=%u images=%u next=%u", src->size, info.count, info.next);
        return "Unsupported artwork index";
    }
    unsigned initial = info.next;
    unsigned number = initial;
    for (;;) {
        int i;
        for (i = 0; i < FORMATS; i++) {
            files[i].height = info.height[i];
            files[i].fd = -1;
            if (!files[i].height) continue;
            snprintf(files[i].name, sizeof files[i].name, ":F%u_%u.ithmb", format[i], number);
            shard_path(i);
            if (exists(path)) break;
        }
        if (i == FORMATS) break;
        if (++number - info.next > 256) return "Artwork file limit reached";
    }

    uint32_t added = 0;
    unsigned count = 0;
    int ok = 1, opened = 0;
    struct cover *c = run->next;
    for (; c && count < MAX_COVERS; c = c->next) {
        if (!needs_cover(c)) continue;
        if (options->stop && options->stop()) {
            run->stopped = 1;
            break;
        }
        int decoded = decode(r, root, c);
        if (decoded <= 0)
            ls_diagnostic("artwork %s | %s", decoded < 0 ? "read failed" : "unsupported or invalid image", c->path);
        if (decoded < 0) {
            run->unreadable = 1;
            decoded = 0;
        }
        if (decoded && !opened) {
            for (int i = 0; i < FORMATS; i++) {
                if (!files[i].height) continue;
                shard_path(i);
                files[i].fd = ls_open_w(path);
                if (files[i].fd < 0) { ok = 0; break; }
                opened++;
            }
        }
        if (decoded) {
            if (!ok || !write_pixels(r, files)) { ok = 0; break; }
            c->id = info.next++;
            added += image((uint8_t *)r->small, c, files, count++);
        }
        run->processed++;
        if (options->art_progress) options->art_progress(run->processed, run->total);
        yield_if_due(r);
    }
    run->next = c;

    for (int i = 0; i < FORMATS; i++) {
        if (files[i].fd < 0) continue;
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
        ls_status(LS_SAVING_ARTWORK);
        error = publish(src, &info, covers, initial, added, r);
        if (!error && flush_for_readback())
            return "Artwork flush failed";
    }
    if (!error) return NULL;
    for (c = covers; c; c = c->next)
        if (c->id >= initial && c->owner) c->id = 0;
    for (int i = 0; i < FORMATS; i++) {
        if (files[i].fd < 0) continue;
        shard_path(i);
        ls_remove(path);
    }
    return error;
}

const char *write_covers(const struct ls_opts *options, struct cover *covers,
                         void *memory, size_t capacity)
{
    struct art_run run = {.next = covers};
    for (struct cover *c = covers; c; c = c->next)
        if (needs_cover(c)) run.total++;
    if (!run.total) return NULL;
    if (options->art_progress) options->art_progress(0, run.total);
    while (run.processed < run.total) {
        struct reader src = {.fd = -1};
        const char *error = process_covers(options, covers, memory, capacity, &src, &run);
        if (src.fd >= 0)
            ls_close(src.fd);
        /* The covers of earlier batches are installed and keep their ids. */
        if (error) return error;
        /* An error leaves the covers without an id for the next sync. */
        if (run.stopped) return "Artwork continues with the next sync";
    }
    return run.unreadable ? "Artwork read failed" : NULL;
}
