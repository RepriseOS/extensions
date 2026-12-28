/* SPDX-License-Identifier: GPL-3.0-only */
#include "emoji.h"
#include "labels.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_ui.h"

/* A bucket contains (little-endian tile number, key length, UTF-8 key)
 * records. Compare the entire sequence, including modifiers and joiners. */
enum {
    SIDE = 19,
    MASK = SIDE * SIDE,
    RGB = SIDE * SIDE * 2,
    BUCKET = 384,
    KEY = 32,
    AWAKE_US = 1000 * 1000,
    CACHE = 32,
    GAP = 4 /* spaces that stand for an emoji in the drawn text */
};

enum { PENDING, PREFETCH, READY, MISSING, DEFERRED };

struct tile {
    struct tile *next;
    uint16_t *pixels;
    uint8_t length;
    uint8_t state;
    uint8_t key[];
};

static rv_extension_handle self;
static struct tile *head;
static struct rv_timer *timer;
static unsigned count, speculative;
static int style;

/* The end of the last tile read off the UI task, and whether the disk ran
 * then. It sleeps no sooner than AWAKE_US later. */
static uint32_t read_at;
static int ran;

/* A tile read off the UI task: its bucket, then its pixels. No fill runs
 * meanwhile, so the tile stays. */
static struct loading {
    struct rv_file *file;
    struct tile *tile;
    uint16_t *pixels;
    uint8_t bucket[BUCKET];
} *loading;

static const char *const fonts[] = {
    [EMOJI_COLOUR] = "emoji-colour",
    [EMOJI_MONO] = "emoji-mono",
    [EMOJI_FLAT] = "emoji-flat",
};

/* Coverage of the three faint dots that stand for a PENDING tile. */
#define DOTS_EDGE 0, 0, 0, 38, 72, 38, 0, 0, 38, 72, 38, 0, 0, 38, 72, 38, 0, 0, 0
#define DOTS_MIDDLE 0, 0, 0, 72, 76, 72, 0, 0, 72, 76, 72, 0, 0, 72, 76, 72, 0, 0, 0
static const uint8_t placeholder[MASK] = {
    [8 * SIDE] = DOTS_EDGE, DOTS_MIDDLE, DOTS_EDGE};

static void discard(struct tile **link)
{
    struct tile *t = *link;
    *link = t->next;
    if (t->pixels)
        rv_free(self, t->pixels);
    count--;
    rv_free(self, t);
}

/* Closing the file cancels its read. */
static void loading_end(void)
{
    if (!loading)
        return;
    rv_file_close(self, loading->file);
    if (loading->pixels)
        rv_free(self, loading->pixels);
    rv_free(self, loading);
    loading = NULL;
}

void emoji_mode(rv_extension_handle owner, int mode)
{
    self = owner;
    loading_end();
    rv_timer_stop(self, &timer);
    speculative = 0;
    while (head)
        discard(&head);
    style = (unsigned)mode < sizeof fonts / sizeof fonts[0] ? mode : EMOJI_OFF;
}

static int read_asset(struct rv_file *file, unsigned offset, void *data, unsigned size)
{
    uint32_t got;
    return rv_file_seek(self, file, offset) == RV_OK &&
           rv_file_read(self, file, data, size, &got) == RV_OK && got == size;
}

static unsigned bucket_offset(const struct tile *t)
{
    uint32_t hash = 0;
    for (unsigned i = 0; i < t->length; i++)
        hash = hash * 131 + t->key[i];
    return ((hash ^ (hash >> 16) ^ (hash >> 8)) & 255) * BUCKET;
}

static int find_slot(const struct tile *t, const uint8_t *bucket)
{
    for (unsigned i = 0; i + 3 <= BUCKET;) {
        unsigned n = bucket[i + 2];
        if (!n || i + 3 + n > BUCKET)
            break;
        if (n == t->length && !memcmp(t->key, bucket + i + 3, n))
            return bucket[i] | (bucket[i + 1] << 8);
        i += 3 + n;
    }
    return -1;
}

static int lookup(struct rv_file *file, const struct tile *t, uint8_t *bucket)
{
    return read_asset(file, bucket_offset(t), bucket, BUCKET) ? find_slot(t, bucket)
                                                              : -1;
}

static unsigned tile_bytes(void)
{
    return MASK + (style == EMOJI_MONO ? 0 : RGB);
}

static void fill(void *arg);

/* A read off the UI task is back. The disk can still sleep: the firmware keeps
 * sectors in memory. */
static void read_ended(void)
{
    uint32_t powered = 0;
    Disk_GetPowerState(&powered);
    ran = powered != 0;
    read_at = Clock_GetMicroseconds();
}

/* The tile has its pixels or is missing; the next ones follow. */
static void tile_loaded(int ok)
{
    struct tile *t = loading->tile;
    int redraw = t->state == PENDING;
    read_ended();
    t->state = MISSING;
    if (ok) {
        t->pixels = loading->pixels;
        loading->pixels = NULL;
        t->state = READY;
    }
    loading_end();
    fill(NULL);
    if (redraw)
        rv_ui_redraw(self);
}

static void pixels_read(void *arg, int result, uint32_t got)
{
    (void)arg;
    tile_loaded(result == RV_OK && got == tile_bytes());
}

static void bucket_read(void *arg, int result, uint32_t got)
{
    (void)arg;
    int slot = result == RV_OK && got == BUCKET
                   ? find_slot(loading->tile, loading->bucket)
                   : -1;
    unsigned bytes = tile_bytes();
    if (slot < 0 || !(loading->pixels = rv_alloc(self, bytes)) ||
        rv_file_seek(self, loading->file, 256 * BUCKET + slot * bytes) != RV_OK) {
        tile_loaded(0);
    } else if (rv_file_read_async(self, loading->file, loading->pixels, bytes,
                                  pixels_read, NULL) != RV_OK) {
        /* The queue is full. Once the disk runs, the tile can load here. */
        loading_end();
        read_ended();
        fill(NULL);
    }
}

/* 1 when a read has just come back and the disk is still powered. A disk that
 * is spinning up is powered too. */
static int disk_runs(void)
{
    uint32_t powered = 0;
    if (ran && Clock_GetMicroseconds() - read_at >= AWAKE_US)
        ran = 0;
    if (ran)
        Disk_GetPowerState(&powered);
    return powered != 0;
}

/* 1 when the first tile without pixels is on its way. Unless the disk runs, a
 * read on the UI task could hold the screen until it has spun up. */
static int load_ahead(void)
{
    struct tile *t = head;
    while (t && t->state != PENDING && t->state != PREFETCH)
        t = t->next;
    if (!t)
        return 0;
    if (disk_runs() || !(loading = rv_alloc(self, sizeof *loading)))
        return 0;
    loading->tile = t;
    loading->pixels = NULL;
    if (rv_asset_open(self, fonts[style], &loading->file) != RV_OK) {
        rv_free(self, loading);
        loading = NULL;
        return 0;
    }
    if (rv_file_seek(self, loading->file, bucket_offset(t)) == RV_OK &&
        rv_file_read_async(self, loading->file, loading->bucket, BUCKET, bucket_read,
                           NULL) == RV_OK)
        return 1;
    loading_end();
    return 0;
}

/* Only the UI timer evicts entries borrowed by draws. An oversized
 * batch keeps its excess keys without pixels. A deferred key becomes
 * eligible again when its reuse distance fits the cache, preventing a
 * redraw loop while more than CACHE distinct emoji are visible. */
static void fill(void *arg)
{
    (void)arg;
    timer = NULL;
    speculative = 0;
    struct rv_file *file = NULL;
    const char *name = fonts[style];
    unsigned bytes = tile_bytes();
    uint8_t bucket[BUCKET];
    unsigned rank = 0;
    int redraw = 0;
    struct tile **link = &head;
    while (*link) {
        struct tile *t = *link;
        if (++rank > CACHE * 2) {
            discard(link);
            continue;
        }
        if (rank > CACHE && t->state != MISSING) {
            if (t->pixels) {
                rv_free(self, t->pixels);
                t->pixels = NULL;
            }
            /* Its line shows the placeholder. */
            redraw |= t->state == PENDING;
            t->state = DEFERRED;
        }
        link = &t->next;
    }
    if (load_ahead()) {
        if (redraw)
            rv_ui_redraw(self);
        return;
    }
    int opened = rv_asset_open(self, name, &file) == RV_OK;
    for (struct tile *t = head; t; t = t->next) {
        if (t->state != PENDING && t->state != PREFETCH)
            continue;
        redraw |= t->state == PENDING;
        t->state = MISSING;
        int slot = opened ? lookup(file, t, bucket) : -1;
        if (slot < 0)
            continue;
        uint16_t *pixels = rv_alloc(self, bytes);
        if (!pixels)
            continue;
        if (!read_asset(file, 256 * BUCKET + slot * bytes, pixels, bytes)) {
            rv_free(self, pixels);
            continue;
        }
        t->pixels = pixels;
        t->state = READY;
    }
    if (opened)
        rv_file_close(self, file);
    if (redraw)
        rv_ui_redraw(self);
}

int emoji_enabled(void)
{
    return style != EMOJI_OFF;
}

static struct tile *request(const uint8_t *key, unsigned n, int prefetch)
{
    struct tile **link = &head;
    /* Protect the hottest half of the cache from list scans. Leave
     * existing hits in place until the renderer actually needs them. */
    struct tile **insert = &head;
    if (prefetch && speculative >= 8)
        return NULL;
    unsigned distance = 0;
    while (*link && ((*link)->length != n || memcmp((*link)->key, key, n))) {
        link = &(*link)->next;
        distance++;
        if (prefetch && distance <= CACHE / 2)
            insert = link;
    }
    struct tile *t = *link;
    if (t && prefetch)
        return NULL;
    if (t)
        *link = t->next;
    else {
        if (count == CACHE * 3)
            return NULL;
        t = rv_alloc(self, sizeof *t + n);
        if (!t)
            return NULL;
        count++;
        t->pixels = NULL;
        memcpy(t->key, key, n);
        t->length = n;
        t->state = prefetch ? PREFETCH : PENDING;
    }
    t->next = *insert;
    *insert = t;
    if ((!prefetch && t->state == PREFETCH) ||
        (t->state == DEFERRED && distance < CACHE))
        t->state = PENDING;
    if ((t->state == PENDING || t->state == PREFETCH) && !timer && !loading) {
        timer = rv_timer_start(self, 1, fill, NULL);
        if (!timer) {
            discard(insert);
            return NULL;
        }
    }
    if (prefetch)
        speculative++;
    return t->state == READY || t->state == PENDING ? t : NULL;
}

/* Accept well-formed UTF-8 and paired CESU-8 surrogates from metadata. */
static unsigned decode(const uint8_t *p, unsigned *out)
{
    unsigned b = p[0];
    if (b < 128) {
        *out = b;
        return b != 0;
    }
    if (b < 0xc2 || b > 0xf4)
        return 0;
    unsigned n = b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
    unsigned cp = b & (0x7f >> n);
    for (unsigned i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80)
            return 0;
        cp = cp * 64 + (p[i] & 63);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10ffff)
        return 0;
    if (cp >= 0xd800 && cp <= 0xdfff) {
        if (cp >= 0xdc00 || p[3] != 0xed || (p[4] & 0xf0) != 0xb0 ||
            (p[5] & 0xc0) != 0x80)
            return 0;
        cp = 0x10000 + ((cp - 0xd800) << 10) + ((p[4] & 15) << 6) + (p[5] & 63);
        n = 6;
    }
    *out = cp;
    return n;
}

static int regional(unsigned cp)
{
    return cp >= 0x1f1e6 && cp <= 0x1f1ff;
}

/* Bare symbols use their Unicode default presentation. */
static int default_emoji(unsigned cp)
{
    static const uint16_t symbols[] = {
#include "emoji_symbols.inc"
    };
    if (cp < 0x231a || cp > 0x2b55)
        return 0;
    for (unsigned i = 0; i < sizeof symbols / sizeof *symbols; i++)
        if (symbols[i] == cp)
            return 1;
    return 0;
}

static unsigned sequence(const uint8_t *p, uint8_t *key, unsigned *length)
{
    unsigned cp, n = decode(p, &cp);
    if (!n || cp == 0xfe0f || cp == 0x200d || cp > 0x1faff ||
        (cp >= 0x10000 && cp < 0x1f000))
        return 0;
    unsigned first = cp, consumed = 0, size = 0;
    int joined = 0;
    do {
        if (cp == 0xfe0e || (joined && cp < 0x2000))
            return 0;
        if (cp != 0xfe0f) {
            if (size + (n == 6 ? 4 : n) > KEY)
                return 0;
            if (n == 6) {
                key[size++] = 0xf0 | (cp >> 18);
                key[size++] = 0x80 | ((cp >> 12) & 63);
                key[size++] = 0x80 | ((cp >> 6) & 63);
                key[size++] = 0x80 | (cp & 63);
            } else {
                memcpy(key + size, p + consumed, n);
                size += n;
            }
        }
        consumed += n;
        joined = cp == 0x200d;
        n = decode(p + consumed, &cp);
    } while (n &&
             (joined || cp == 0x200d || cp == 0xfe0f || cp == 0xfe0e || cp == 0x20e3 ||
              (cp >= 0x1f3fb && cp <= 0x1f3ff) || (cp >= 0xe0020 && cp <= 0xe007f) ||
              (regional(first) && size == 4 && regional(cp))));
    if (!size ||
        (first < 128 &&
         (size != 4 || key[1] != 0xe2 || key[2] != 0x83 || key[3] != 0xa3)) ||
        (first < 0x1f000 && consumed == size && size <= 3 && !default_emoji(first)))
        return 0;
    *length = size;
    return consumed;
}

/* U+2460..U+247F are neutral in the bidi algorithm. Represent each
 * complete cluster by one neutral character until visual order is known.
 * Never reinterpret a circled number in the original label. */
static int scan(struct emoji_line *line, const char *text)
{
    if (!text || (style == EMOJI_OFF && (!line || !bidi_rtl_length(text, FIELD_BYTES))))
        return 0;
    const uint8_t *p = (const void *)text;
    unsigned start = 0, out = 0;
    unsigned bytes = 0;
    while (bytes < FIELD_BYTES && p[bytes]) {
        if (style != EMOJI_OFF && p[bytes] == 0xe2 && p[bytes + 1] == 0x91 &&
            (p[bytes + 2] & 0xe0) == 0xa0)
            return 0;
        bytes++;
    }
    if (bytes == FIELD_BYTES)
        return 0;
    for (unsigned i = 0; i < bytes;) {
        if (p[i] < 0xe2 &&
            !((p[i] == '#' || p[i] == '*' || (p[i] >= '0' && p[i] <= '9')) &&
              p[i + 1] >= 0xe2) &&
            p[i] != 0xc2) {
            i++;
            continue;
        }

        uint8_t key[KEY];
        unsigned length;
        unsigned n = sequence(p + i, key, &length);
        if (!n) {
            i++;
            continue;
        }
        /* In a reordered title, a supplementary emoji can hide adjacent
         * Hebrew letters in Apple's renderer. Keep its word boundary. */
        if (style == EMOJI_OFF) {
            if (key[0] >= 0xf0) {
                memcpy(line->text + out, p + start, i - start);
                out += i - start;
                line->text[out++] = ' ';
                start = i + n;
            }
            i += n;
            continue;
        }
        struct tile *t = request(key, length, !line);
        if (!line || !t) {
            i += n;
            continue;
        }
        memcpy(line->text + out, p + start, i - start);
        out += i - start;
        line->marks[line->count++].tile = t;
        line->text[out] = (char)0xe2;
        line->text[out + 1] = (char)0x91;
        line->text[out + 2] = (char)(0x9f + line->count);
        out += 3;
        i += n;
        start = i;
        if (line->count == EMOJI_LIMIT)
            break;
    }
    if (!start)
        return 0;
    memcpy(line->text + out, p + start, bytes - start + 1);
    return 1;
}

void emoji_prefetch(const char *text)
{
    scan(NULL, text);
}

int emoji_prepare(struct emoji_line *line, const char *text, char *visual,
                  struct label_cache *labels)
{
    line->count = 0;
    line->text = visual;
    if (!scan(line, text))
        return 0;
    char reordered[FIELD_BYTES];
    if (label_visual(labels, visual, reordered, sizeof reordered) == reordered)
        memcpy(visual, reordered, strlen(reordered) + 1);
    if (!line->count)
        return 1;
    uint32_t found = 0;
    uint8_t *q = (void *)line->text;
    unsigned end = strlen(line->text);
    for (unsigned i = 0; q[i]; i++) {
        if (q[i] == 0xe2 && q[i + 1] == 0x91 && (q[i + 2] & 0xe0) == 0xa0) {
            unsigned index = q[i + 2] - 0xa0;
            if (index >= line->count || (found & (1u << index)))
                return 0;
            found |= 1u << index;
            line->marks[index].offset = i;
            memmove(q + i + GAP, q + i + 3, end - i - 2);
            memset(q + i, ' ', GAP);
            end += GAP - 3;
            i += GAP - 1;
        }
    }
    return found == (UINT32_MAX >> (32 - line->count));
}

/* An output pixel of a smaller tile covers up to three tile pixels per
 * axis while the side is SMALLEST or more. first[i] is the first one.
 * weight[i] holds their shares of 256. */
enum { SMALLEST = (SIDE + 1) / 2 };

struct taps {
    uint8_t first[SIDE];
    uint16_t weight[SIDE][3];
};

static void area_taps(struct taps *taps, int side)
{
    for (int i = 0; i < side; i++) {
        /* Output i covers [i * SIDE, (i + 1) * SIDE) in units of 1 / side
         * tile pixel. Below SMALLEST it takes the nearest tile pixel. */
        int start = i * SIDE, end = start + SIDE, used = 0;
        int first = side < SMALLEST ? (start + end) / 2 / side : start / side;
        taps->first[i] = (uint8_t)first;
        for (int k = 0; k < 3; k++) {
            int from = (first + k) * side, to = from + side;
            int overlap = (end < to ? end : to) - (start > from ? start : from);
            int share = side >= SMALLEST && overlap > 0 && first + k < SIDE
                            ? overlap * 256 / SIDE
                            : 0;
            taps->weight[i][k] = (uint16_t)share;
            used += share;
        }
        taps->weight[i][0] += (uint16_t)(256 - used);
    }
}

/* The tile's colour and coverage at output pixel (row, col). Colour is
 * weighted by coverage. Transparent pixels add no colour. */
static unsigned sample(const uint16_t *tile, const uint8_t *mask, int colour,
                       const struct taps *taps, int row, int col, unsigned *rgb)
{
    if (!taps) {
        unsigned k = row * SIDE + col;
        if (colour)
            *rgb = tile[k];
        return mask[k];
    }
    /* Sums are in 1/65536 of a tile pixel's weight, exact for opaque tiles. */
    unsigned coverage = 0, r = 0, g = 0, b = 0;
    for (int y = 0; y < 3; y++) {
        unsigned wy = taps->weight[row][y];
        if (!wy)
            continue;
        unsigned base = (taps->first[row] + y) * SIDE + taps->first[col];
        unsigned row_a = 0, row_r = 0, row_g = 0, row_b = 0;
        for (int x = 0; x < 3; x++) {
            unsigned wx = taps->weight[col][x];
            unsigned a = wx ? wx * mask[base + x] : 0;
            if (!a)
                continue;
            row_a += a;
            if (colour) {
                unsigned c = tile[base + x];
                row_r += a * (c >> 11);
                row_g += a * ((c >> 5) & 63);
                row_b += a * (c & 31);
            }
        }
        coverage += wy * row_a;
        r += wy * row_r;
        g += wy * row_g;
        b += wy * row_b;
    }
    if (colour && coverage) {
        /* One division per pixel; ARM9 divides in software. */
        uint64_t inverse = UINT32_MAX / coverage;
        *rgb = (unsigned)((r * inverse + (1ull << 31)) >> 32) << 11 |
               (unsigned)((g * inverse + (1ull << 31)) >> 32) << 5 |
               (unsigned)((b * inverse + (1ull << 31)) >> 32);
    }
    return (coverage + 32768) >> 16;
}

/* The scrolling mask starts with the view's left padding. Its width
 * includes that padding, while MeasureUtf8 returns just the text advance.
 * Use the full mask even when Apple copies only a wrapped fragment. */
static int marquee_left(void *graphics, const char *text, int cache_width,
                        int destination_left, int source_left)
{
    int inset = cache_width - GraphicsContext_MeasureUtf8(graphics, text);
    return destination_left - source_left + (inset > 0 ? inset : 0);
}

/* v / 255 for v up to 65534, without a call to the division routine. */
static unsigned div255(unsigned v)
{
    return (v + 1 + (v >> 8)) >> 8;
}

static void blend(uint8_t *p, unsigned r, unsigned g, unsigned b, unsigned a)
{
    /* Now Playing has a transparent text plane. */
    if (a == 255 || !p[3]) {
        p[0] = b;
        p[1] = g;
        p[2] = r;
        p[3] = a;
        return;
    }
    if (p[3] == 255) {
        p[0] = div255(b * a + p[0] * (255 - a) + 127);
        p[1] = div255(g * a + p[1] * (255 - a) + 127);
        p[2] = div255(r * a + p[2] * (255 - a) + 127);
        return;
    }
    unsigned under = div255(p[3] * (255 - a) + 127);
    unsigned opacity = under + a;
    p[0] = (b * a + p[0] * under) / opacity;
    p[1] = (g * a + p[1] * under) / opacity;
    p[2] = (r * a + p[2] * under) / opacity;
    p[3] = opacity;
}

/* Apple draws the surrounding text. The prefix widths include its font
 * metrics and the same spaces used when building the scrolling mask. */
void emoji_paint(struct emoji_line *line, void *graphics, const int32_t *bounds,
                 int align, int baseline, const struct emoji_marquee *marquee)
{
    uint8_t *gc = graphics;
    uint8_t *bitmap = RV_FIELD(gc, GraphicsContext_bitmap, uint8_t *);
    if (!bitmap || !line->count)
        return;
    uint8_t *pixels = RV_FIELD(bitmap, Bitmap_pixels, uint8_t *);
    int stride = RV_FIELD(bitmap, Bitmap_stride, int);
    int format = RV_FIELD(bitmap, Bitmap_format, uint16_t);
    const int32_t *area = (void *)(bitmap + Bitmap_bounds);
    const int32_t *clip = (void *)(gc + GraphicsContext_clip_top);
    if (!pixels || format != BMapFormat_BGRA8888 || area[0] || area[1] || stride <= 0 ||
        area[3] > stride / 4)
        return;
    int x0 = RV_FIELD(gc, GraphicsContext_origin_x, int);
    int y0 = RV_FIELD(gc, GraphicsContext_origin_y, int);
    int width = bounds[3] - bounds[1];
    int height = bounds[2] - bounds[0];
    int space = GraphicsContext_MeasureUtf8(gc, "    ");
    int side = space - 1 < height ? space - 1 : height;
    if (side <= 0 || side > 80)
        return;
    if (side > SIDE)
        side = SIDE;
    /* Centre the tile on the capitals, an odd pixel above. Helvetica's are a pixel lower than its
     * ascent at the sizes of titles and detail lines. Theme fonts have the
     * same ascent and capitals of about that height. */
    int top = bounds[0] + (height - side + 1) / 2;
    if (baseline != EMOJI_CENTRE) {
        int capitals = GraphicsContext_GetFontAscent(gc) - 1;
        top = baseline - capitals + ((capitals - side) >> 1);
        /* The line's box clips the tile. */
        if (top > bounds[2] - side)
            top = bounds[2] - side;
        if (top < bounds[0])
            top = bounds[0];
    }
    int left = bounds[1];
    if (marquee)
        left = marquee_left(gc, line->text, marquee->cache_width, left,
                            marquee->source[1]);
    else if (align != TextAlign_Left) {
        int pad = width - GraphicsContext_MeasureUtf8(gc, line->text);
        if (pad > 0)
            left += align == TextAlign_Center ? pad / 2 : pad;
    }
    const uint8_t *ink = gc + GraphicsContext_color;
    /* Titles use the native size. Smaller text averages the tile. */
    struct taps taps;
    if (side < SIDE)
        area_taps(&taps, side);
    int first = clip[1] > 0 ? clip[1] : 0;
    int end = clip[3] < area[3] ? clip[3] : area[3];
    if (first < bounds[1] + x0)
        first = bounds[1] + x0;
    if (end > bounds[3] + x0)
        end = bounds[3] + x0;
    for (unsigned i = 0; i < line->count; i++) {
        const struct tile *t = line->marks[i].tile;
        if (t->state != READY && t->state != PENDING)
            continue;
        char *mark = line->text + line->marks[i].offset;
        *mark = 0;
        int x = left + GraphicsContext_MeasureUtf8(gc, line->text) + (space - side) / 2;
        *mark = ' ';
        if (x + side > bounds[3] && !marquee)
            continue;
        int start = first - (x + x0);
        int stop = end - (x + x0);
        if (start < 0)
            start = 0;
        if (stop > side)
            stop = side;
        if (start >= stop)
            continue;
        /* The placeholder and Monochrome tiles take the text colour. */
        int colour = t->state == READY && style != EMOJI_MONO;
        const uint16_t *tile = t->pixels;
        const uint8_t *mask = t->state == PENDING
                                  ? placeholder
                                  : (const uint8_t *)tile + (colour ? RGB : 0);
        for (int row = 0; row < side; row++) {
            int y = top + row + y0;
            if (y < 0 || y >= area[2] || y < clip[0] || y >= clip[2])
                continue;
            uint8_t *p = pixels + (unsigned)y * stride + (x + x0 + start) * 4;
            for (int col = start; col < stop; col++, p += 4) {
                unsigned rgb = 0;
                unsigned a = sample(tile, mask, colour, side < SIDE ? &taps : NULL, row,
                                    col, &rgb);
                if (marquee && a) {
                    int d =
                        marquee->rtl ? x + col - bounds[1] : bounds[3] - 1 - x - col;
                    static const uint8_t fade[] = {73, 110, 147, 184, 220};
                    if ((unsigned)d < sizeof fade)
                        a = a * fade[d] >> 8;
                }
                if (!a)
                    continue;
                unsigned r = ink[0], g = ink[1], b = ink[2];
                if (colour) {
                    r = (rgb >> 8) & 248;
                    g = (rgb >> 3) & 252;
                    b = (rgb << 3) & 248;
                    r |= r >> 5;
                    g |= g >> 6;
                    b |= b >> 5;
                }
                blend(p, r, g, b, a > 255 ? 255 : a);
            }
        }
    }
}
