/* SPDX-License-Identifier: GPL-3.0-only */

/* Single-pass non-interlaced, 8-bit PNG. */
static uint32_t big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static int distance(int n)
{
    return n < 0 ? -n : n;
}

static int paeth(int a, int b, int c)
{
    int da = distance(b - c), db = distance(a - c), dc = distance(a + b - 2 * c);

    if (da <= db && da <= dc) {
        return a;
    }
    return db <= dc ? b : c;
}

static int png_row(struct raster *r)
{
    struct png *p = &r->png;
    unsigned line = p->row & 1;
    uint8_t *row = p->raw[line] + 1, *prev = p->raw[1 - line] + 1;
    unsigned filter = row[-1];
    uint8_t *dst;

    if (filter > 4) {
        return 0;
    }

    for (unsigned i = 0; filter && i < r->width * p->bpp; ++i) {
        unsigned a = i >= p->bpp ? row[i - p->bpp] : 0, b = prev[i];

        if (filter == 1) {
            row[i] += a;
        }
        if (filter == 2) {
            row[i] += b;
        }
        if (filter == 3) {
            row[i] += (a + b) / 2;
        }
        if (filter == 4) {
            row[i] += paeth(a, b, i >= p->bpp ? prev[i - p->bpp] : 0);
        }
    }

    dst = p->rgb[line];

    for (unsigned i = 0; i < r->width; i++, row += p->bpp) {
        const uint8_t *color = row;
        unsigned alpha = 255;

        if (p->color == 3) {
            if (*row >= p->colors) {
                return 0;
            }
            color = p->palette[*row];
            alpha = p->alpha[*row];
        } else if (p->color & 4) {
            alpha = row[p->bpp - 1];
        }

        for (int k = 0; k < 3; ++k) {
            unsigned c = color[(p->color & 2) ? k : 0];
            *dst++ = (c * alpha + 127) / 255;
        }
    }

    while (r->next < r->rows) {
        struct sample y = r->y[r->next];

        if ((unsigned)y.index + (y.weight != 0) > p->row) {
            break;
        }

        resize_row(r, p->rgb[y.index & 1], p->rgb[line]);
    }

    ++p->row;
    yield_if_due(r);
    return 1;
}

static void *png_alloc(void *opaque, unsigned items, unsigned size)
{
    struct png *p = opaque;
    unsigned bytes = (items * size + 7) & ~7u;

    if (bytes > sizeof(p->heap) - p->taken) {
        return NULL;
    }
    p->taken += bytes;
    return (uint8_t *)p->heap + p->taken - bytes;
}

/* The heap goes with the picture. */
static void png_free(void *opaque, void *memory)
{
    (void)opaque;
    (void)memory;
}

/* One at the end of the data with every row complete, zero for more data or -1 on
 * failure. Zlib_Inflate checks the checksum at the end. */
static int png_data(struct raster *r, const uint8_t *data, size_t bytes)
{
    struct png *p = &r->png;
    unsigned stride = r->width * p->bpp + 1;

    p->stream.next_in = (uint8_t *)data;
    p->stream.avail_in = bytes;
    while (1) {
        int status;

        if (p->row < r->height) {
            p->stream.next_out = p->raw[p->row & 1] + p->used;
            p->stream.avail_out = stride - p->used;
            status = Zlib_Inflate(&p->stream, 0);
            p->used = stride - p->stream.avail_out;
            if (p->used == stride) {
                if (!png_row(r)) {
                    return -1;
                }
                p->used = 0;
            }
        } else {
            uint8_t extra;

            p->stream.next_out = &extra;
            p->stream.avail_out = 1;
            status = Zlib_Inflate(&p->stream, 0);
            if (!p->stream.avail_out) {
                return -1;
            }
        }
        if (status == 1) {
            return !p->stream.avail_in && p->row == r->height && !p->used ? 1 : -1;
        }
        if (status) {
            return status == -5 ? 0 : -1; /* -5: all input is used */
        }
    }
}

/* One if complete, zero for more data or -1 on failure. */
static int read_png_data(struct raster *r, JDEC *io, uint32_t n, int done)
{
    while (n) {
        unsigned bytes = n < WORK ? n : WORK;

        if (done || input(io, (uint8_t *)r->pool, bytes) != bytes) {
            return -1;
        }

        done = png_data(r, (uint8_t *)r->pool, bytes);
        if (done < 0) {
            return -1;
        }

        n -= bytes;
    }
    return done;
}

static int decode_png(struct raster *r, JDEC *io)
{
    struct png *p = &r->png;
    uint8_t header[25];
    unsigned w, h;
    int done;

    if (input(io, header, 25) != 25 || big32(header) != 13 || memcmp(header + 4, "IHDR", 4)) {
        return 0;
    }

    w = big32(header + 8);
    h = big32(header + 12);
    if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || header[16] != 8 || header[18] || header[19] ||
        header[20]) {
        return 0;
    }

    static const uint8_t channels[] = {1, 0, 3, 1, 2, 0, 4};

    if (header[17] >= sizeof(channels) || !channels[header[17]]) {
        return 0;
    }

    prepare(r, w, h);
    memset(p, 0, sizeof(*p));
    memset(p->alpha, 255, sizeof(p->alpha));
    p->color = header[17];
    p->bpp = channels[p->color];
    p->stream.opaque = p;
    p->stream.zalloc = png_alloc;
    p->stream.zfree = png_free;
    if (Zlib_InflateInit(&p->stream, "1.2.3", sizeof(p->stream))) {
        return 0;
    }
    done = 0;

    while (r->end - r->position >= 12) {
        uint32_t n;

        if (input(io, header, 8) != 8) {
            return 0;
        }

        n = big32(header);
        if (n > r->end - r->position - 4) {
            return 0;
        }
        if (!memcmp(header + 4, "IDAT", 4)) {
            done = read_png_data(r, io, n, done);
            if (done < 0) {
                return 0;
            }
        } else if (!memcmp(header + 4, "PLTE", 4)) {
            if (n > sizeof(p->palette) || n % 3 || input(io, (uint8_t *)p->palette, n) != n) {
                return 0;
            }
            p->colors = n / 3;
        } else if (!memcmp(header + 4, "tRNS", 4) && p->color == 3) {
            if (n > sizeof(p->alpha) || input(io, p->alpha, n) != n) {
                return 0;
            }
        } else if (!memcmp(header + 4, "IEND", 4)) {
            return !n && done;
        } else if (!(header[4] & 32) || input(io, NULL, n) != n) {
            return 0;
        }
        if (input(io, header, 4) != 4) {
            return 0;
        }
    }

    return 0;
}
