/* SPDX-License-Identifier: GPL-3.0-only */

#include "internal.h"

#include "../jpeg/tjpgd.h"
#include "png.h"
#if defined(__arm__)
#include "rv_system.h"
#endif

struct sample {
    uint16_t index;
    uint16_t weight;
};

/* Shared artwork decoder workspace. */
struct raster {
    int fd;
    int read_error;
    uint32_t position;
    uint32_t end;
    unsigned width;
    unsigned height;
    unsigned left;
    unsigned top;
    unsigned cols;
    unsigned rows;
    unsigned next;
    struct sample x[SIDE];
    struct sample y[SIDE];
    uint32_t last_yield;
    uint16_t pixels[SIDE * SIDE];

    union {
        struct png png;
        uint8_t lines[17][STRIDE * 3];
        uint16_t small[128 * 128];
    };

    uint32_t pool[WORK / 4];
};

void yield_if_due(struct raster *r)
{
#if defined(__arm__)
    uint32_t now = rv_clock_us();

    if (now - r->last_yield >= 32000) {
        rv_task_sleep(1);
        r->last_yield = rv_clock_us();
    }
#else
    (void)r;
#endif
}

static size_t input(JDEC *jd, uint8_t *out, size_t count)
{
    struct raster *r = jd->device;

    if (count > r->end - r->position) {
        count = r->end - r->position;
    }
    if (out != NULL) {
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
    for (unsigned i = 0; i < out; ++i) {
        unsigned center = (2 * i + 1) * in * 128 / out;
        unsigned at = center < 128 ? 0 : center - 128;

        if (at >= (in - 1) * 256) {
            at = (in - 1) * 256;
        }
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
    memset(r->pixels, 0, sizeof(r->pixels));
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
        for (unsigned x = 0; x < r->cols; x++, a += 3) {
            dst[x] = ((a[0] >> 3) << 11) | ((a[1] >> 2) << 5) | (a[2] >> 3);
        }
        return;
    }

    for (unsigned x = 0; x < r->cols; ++x) {
        unsigned i = 3 * r->x[x].index, wx = r->x[x].weight;
        unsigned j = wx ? i + 3 : i;
        unsigned rgb[3];

        for (unsigned k = 0; k < 3; ++k) {
            rgb[k] = blend(blend(a[i + k], a[j + k], wx), blend(b[i + k], b[j + k], wx), wy);
        }
        dst[x] = ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
    }
}

/* JPEG arrives in tiles. Retain the last row of each strip for interpolation. */
static int output(JDEC *jd, void *bitmap, JRECT *rect)
{
    struct raster *r = jd->device;
    const uint8_t *src = bitmap;
    unsigned bytes;

    if (rect->bottom >= r->height || rect->right >= r->width) {
        return 0;
    }
    if (!rect->left) {
        yield_if_due(r);
    }

    bytes = 3 * (rect->right - rect->left + 1);

    for (unsigned y = rect->top; y <= rect->bottom; ++y) {
        memcpy(r->lines[1 + y - rect->top] + 3 * rect->left, src, bytes);
        src += bytes;
    }
    if (rect->right + 1u != r->width) {
        return 1;
    }

    while (r->next < r->rows) {
        struct sample y = r->y[r->next];
        unsigned last = y.index + (y.weight != 0);

        if (last > rect->bottom) {
            break;
        }

        resize_row(r, r->lines[1 + y.index - rect->top], r->lines[1 + last - rect->top]);
    }

    memcpy(r->lines[0], r->lines[1 + rect->bottom - rect->top], 3 * r->width);
    return 1;
}

#include "png.inc"

int decode_cover(struct raster *r, const char *root, struct cover *cover)
{
    static char art_path[1024];
    int ok;

    if (!ls_path(art_path, sizeof(art_path), root, cover->path)) {
        return -1;
    }
    if (cover->offset > INT32_MAX || cover->size > INT32_MAX - cover->offset) {
        return 0;
    }

    r->fd = ls_open_r(art_path);
    if (r->fd < 0) {
        return -1;
    }

    r->position = cover->offset;
    r->end = cover->offset + cover->size;
    ok = 0;
    JDEC jd = {0};
    jd.device = r;
    uint8_t magic[8] = {0};

    r->read_error = ls_seek(r->fd, r->position) < 0;
    if (!r->read_error && input(&jd, magic, 8) == 8 && !memcmp(magic, "\x89PNG\r\n\x1a\n", 8)) {
        ok = decode_png(r, &jd);
    } else if (!r->read_error && magic[0] == 0xff && magic[1] == 0xd8) {
        r->position = cover->offset;
        r->read_error = ls_seek(r->fd, r->position) < 0;
        if (!r->read_error && jd_prepare(&jd, input, r->pool, WORK, r) == JDR_OK && jd.width && jd.height &&
            jd.width <= MAX_SIDE && jd.height <= MAX_SIDE) {
            unsigned span = jd.width > jd.height ? jd.width : jd.height;
            unsigned scale = 0;
            while (scale < 3 && (span >> (scale + 1)) >= SIDE) {
                ++scale;
            }
            if (jd.progressive) {
                scale = 3;
            }
            if ((jd.width >> scale) && (jd.height >> scale)) {
                prepare(r, jd.width >> scale, jd.height >> scale);
                ok = jd_decomp(&jd, output, scale) == JDR_OK && r->next == r->rows;
            }
        }
    }
    if (ls_close(r->fd) || r->read_error) {
        return -1;
    }

    return ok;
}

static uint16_t average_pixel(const uint16_t *pixels, unsigned x0, unsigned x1, unsigned y0, unsigned y1)
{
    unsigned red = 0, green = 0, blue = 0;
    unsigned n;

    for (unsigned j = y0; j < y1; ++j) {
        for (unsigned k = x0; k < x1; ++k) {
            uint16_t color = pixels[j * SIDE + k];
            red += color >> 11;
            green += (color >> 5) & 63;
            blue += color & 31;
        }
    }

    n = (x1 - x0) * (y1 - y0);
    return ((red + n / 2) / n << 11) | ((green + n / 2) / n << 5) | ((blue + n / 2) / n);
}

static void scale_thumbnail(struct raster *r, unsigned width, unsigned height)
{
    for (unsigned y = 0; y < height; ++y) {
        unsigned y0 = y * SIDE / height, y1 = (y + 1) * SIDE / height;

        for (unsigned x = 0; x < width; ++x) {
            unsigned x0 = x * SIDE / width, x1 = (x + 1) * SIDE / width;
            r->small[y * width + x] = average_pixel(r->pixels, x0, x1, y0, y1);
        }
    }
}

int write_pixels(struct raster *r, struct shard *art_files)
{
    /* The two 128px formats share the same pixels. */
    static const unsigned order[FORMATS] = {0, 3, 1, 2};

    for (int index = 0; index < FORMATS; ++index) {
        unsigned i = order[index], width = art_side[i], height = art_files[i].height;
        const uint16_t *pixels;
        long bytes;

        if (!height) {
            continue;
        }

        pixels = r->pixels;
        if (i == 3 && art_files[0].height) {
            pixels = r->small;
        } else if (width != SIDE) {
            scale_thumbnail(r, width, height);
            pixels = r->small;
        }
        bytes = width * height * 2;
        if (!write_art_bytes(art_files[i].fd, (const uint8_t *)pixels, bytes)) {
            return 0;
        }

        yield_if_due(r);
    }
    return 1;
}

size_t raster_size(void)
{
    return sizeof(struct raster);
}

void raster_init(struct raster *r)
{
    r->last_yield = 0;
}

/* Reuse thumbnail scratch for image records. */
uint8_t *raster_row(struct raster *r)
{
    return (uint8_t *)r->small;
}

/* Reuse decoded pixels for aligned index I/O. */
uint8_t *raster_buffer(struct raster *r)
{
    /* Decoding is finished. Reuse the pixel storage with room for alignment. */
    _Static_assert(sizeof(r->pixels) >= WINDOW + ALIGNMENT - 1, "artwork read buffer too small");
    return aligned_buffer(r->pixels);
}
