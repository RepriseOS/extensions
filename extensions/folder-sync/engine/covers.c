// SPDX-License-Identifier: GPL-3.0-only
#include "covers.h"
#include "rv_libc.h"
#include "tags_private.h"

#define ARTWORK "/iPod_Control/Artwork/"

enum {
    MARK = 0x31534652,
    SIDE = 320,
    SAMPLE = 4096,
    HEAD = 132,
    PART = 96,
    LIST = 92,
    IMAGE = 152,
    LAST = 120,
    FORMAT = 124,
    FIRST_ID = 100,
    WINDOW = 65536,
};

static const char index_path[] = ARTWORK "ArtworkDB";
static const char new_path[] = ARTWORK "ArtworkDB.rfs-new";
static const char old_path[] = ARTWORK "ArtworkDB.rfs-old";

enum { SIZE_1055, SIZE_1060, SIZE_1061, SIZE_1068 };

static const struct {
    uint16_t id, width, height;
} known_sizes[COVER_SIZES] = {{1055, 128, 128}, {1060, 320, 320}, {1061, 56, 56}, {1068, 128, 128}};

static void *get(struct covers *c, uint32_t bytes)
{
    return c->heap.alloc(c->heap.handle, bytes);
}

static void drop(struct covers *c, void *memory)
{
    if (memory) {
        c->heap.release(c->heap.handle, memory);
    }
}

static struct image *add_image(struct covers *c)
{
    if (c->count == c->most) {
        uint32_t most = c->most + c->most / 2 + 128;
        struct image *more = get(c, most * sizeof *more);
        if (!more) {
            return NULL;
        }
        if (c->images) {
            memcpy(more, c->images, c->count * sizeof *more);
            drop(c, c->images);
        }
        c->images = more;
        c->most = most;
    }
    struct image *image = &c->images[c->count++];
    *image = (struct image){0};
    return image;
}

struct image *covers_find(const struct covers *c, uint32_t id)
{
    /* The IDs of an index rise mostly. */
    uint32_t low = 0, high = c->old;
    while (low < high) {
        uint32_t mid = (low + high) / 2;
        if (c->images[mid].id < id) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    if (id && low < c->old && c->images[low].id == id) {
        return &c->images[low];
    }
    uint32_t first = c->unordered ? 0 : c->old;
    for (uint32_t i = c->count; id && i > first;) {
        i--;
        if (c->images[i].id == id) {
            return &c->images[i];
        }
    }
    return NULL;
}

/* ---- ArtworkDB ---- */

struct index {
    struct cursor in;
    uint32_t images, images_end; /* the list and where another image goes */
    uint32_t part;               /* of the images */
    uint32_t files;              /* the highest number in a file name */
};

/* "F1060_100.ithmb": the 100. */
static uint32_t file_number(const unsigned char *p, uint32_t bytes)
{
    uint32_t n = 0;
    int counts = 0;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = p[i] | p[i + 1] << 8;
        if (c == '_') {
            counts = 1;
            n = 0;
        } else if (counts && c >= '0' && c <= '9' && n < 100000000) {
            n = n * 10 + c - '0';
        } else {
            counts = 0;
        }
    }
    return n;
}

static enum result read_image(struct covers *c, struct index *x, uint32_t at, uint32_t limit, uint32_t *end)
{
    struct record image, thumb, name;
    const unsigned char *p = record_open(&x->in, at, limit, "mhii", 0x34, &image);
    p = p ? record_view(&x->in, at, image.body - at < IMAGE ? image.body - at : IMAGE, limit) : NULL;
    if (!p) {
        return x->in.error;
    }
    struct image *i = add_image(c);
    if (!i) {
        return STOPPED;
    }
    i->id = word(p + 16);
    c->unordered |= c->count > 1 && (i - 1)->id > i->id;
    i->bytes = word(p + 0x30);
    if (image.body - at >= IMAGE && word(p + 0x88) == MARK) {
        i->print = word(p + 0x8c);
        i->modified = word(p + 0x90);
    }
    c->next = i->id >= c->next ? i->id + 1 : c->next;
    uint32_t each = image.body;
    for (uint32_t n = image.kind; n--; each = thumb.end) {
        if (!record_open(&x->in, each, image.end, "mhod", 16, &thumb)) {
            return x->in.error;
        }
        if ((thumb.kind & 0xffff) != 2) {
            continue;
        }
        struct record inner;
        if (!record_open(&x->in, thumb.body, thumb.end, "mhni", 0x24, &inner)) {
            return x->in.error;
        }
        if (inner.kind && record_open(&x->in, inner.body, inner.end, "mhod", 24, &name)) {
            p = record_view(&x->in, name.body, 12, name.end);
            uint32_t bytes = p ? word(p) : 0;
            p = p && bytes <= 512 ? record_view(&x->in, name.body + 12, bytes, name.end) : NULL;
            uint32_t number = p ? file_number(p, bytes) : 0;
            x->files = number > x->files ? number : x->files;
        }
        if (x->in.error == IO_ERROR) {
            return IO_ERROR;
        }
    }
    *end = image.end;
    return COMPLETE;
}

/* The list in a part: where its records start and how many there are. */
static const unsigned char *open_list(struct index *x, const struct record *part, const char *tag)
{
    const unsigned char *p = record_view(&x->in, part->body, 12, part->end);
    return p && !memcmp(p, tag, 4) && word(p + 4) >= 12 && word(p + 4) <= part->end - part->body ? p : NULL;
}

static const char *read_index(struct covers *c, struct index *x)
{
    static const char damaged[] = "ArtworkDB is damaged";
    struct record root, part;
    const unsigned char *p = record_open(&x->in, 0, x->in.file.size, "mhfd", 0x20, &root);
    p = p ? record_view(&x->in, 0, 0x20, root.end) : NULL;
    if (!p || root.end != x->in.file.size) {
        return damaged;
    }
    uint32_t parts = word(p + 0x14), next = word(p + 0x1c), at = root.body, formats = 0;
    c->next = next > c->next ? next : c->next;
    for (; parts--; at = part.end) {
        if (!record_open(&x->in, at, root.end, "mhsd", 16, &part)) {
            return damaged;
        }
        uint32_t kind = part.kind & 0xffff;
        if (kind != 1 && kind != 3) {
            continue;
        }
        p = open_list(x, &part, kind == 1 ? "mhli" : "mhlf");
        if (!p || (kind == 1 && x->images)) {
            return damaged;
        }
        uint32_t each = part.body + word(p + 4), count = word(p + 8);
        if (kind == 1) {
            x->part = at;
            x->images = part.body;
            for (; count--;) {
                enum result r = read_image(c, x, each, part.end, &each);
                if (r != COMPLETE) {
                    c->unread |= r == STOPPED;
                    return r == STOPPED ? "not enough memory" : damaged;
                }
            }
            x->images_end = each;
            if (each != part.end) {
                return damaged;
            }
            continue;
        }
        for (uint32_t size; count--; each += size) {
            p = record_view(&x->in, each, 0x18, part.end);
            size = p ? word(p + 4) : 0;
            if (!p || memcmp(p, "mhif", 4) || size < 0x18 || size > part.end - each) {
                return damaged;
            }
            for (int i = 0; i < COVER_SIZES; i++) {
                struct cover_size *s = &c->sizes[i];
                if (word(p + 16) == s->id) {
                    /* The iPod has a small size with one row less. */
                    s->height = s->id == 1061 && word(p + 20) == 56 * 55 * 2 ? 55 : s->height;
                    s->bytes = s->width * s->height * 2u;
                    if (word(p + 20) != s->bytes) {
                        return "ArtworkDB has a size this iPod does not use";
                    }
                    s->there = 1;
                    formats++;
                }
            }
        }
    }
    if (!x->images || !formats) {
        return "ArtworkDB has no size this iPod uses";
    }
    c->next = x->files >= c->next ? x->files + 1 : c->next;
    c->part = x->part;
    c->list = x->images;
    c->list_end = x->images_end;
    return NULL;
}

static int open_index(struct covers *c, const char *path, struct index *x, struct disk_file *file)
{
    x->in.block = get(c, WINDOW);
    x->in.room = WINDOW;
    if (!x->in.block || disk_open(file, path) != OPENED) {
        return 1;
    }
    x->in.file = disk_source(file);
    return 0;
}

enum covers_state covers_open(struct covers *c)
{
    struct index x = {0};
    struct disk_file file = {0};
    if (c->state != COVERS_CLOSED) {
        return c->state;
    }
    c->state = COVERS_OFF;
    enum opened now = disk_there(index_path), backup = disk_there(old_path);
    if (now == OPEN_FAILED || (now == OPEN_MISSING && backup == OPEN_FAILED)) {
        c->why = "ArtworkDB cannot be read";
        c->unread = 1;
        return c->state;
    }
    /* An ID that a song has is taken, even when ArtworkDB is gone. */
    c->next = c->next > FIRST_ID ? c->next : FIRST_ID;
    c->there = now == OPENED || backup == OPENED;
    for (int i = 0; i < COVER_SIZES; i++) {
        struct cover_size *size = &c->sizes[i];
        size->id = known_sizes[i].id;
        size->width = known_sizes[i].width;
        size->height = known_sizes[i].height;
        size->bytes = size->width * size->height * 2u;
        size->there = !c->there;
    }
    if (c->there) {
        c->unread = open_index(c, now == OPENED ? index_path : old_path, &x, &file);
        c->why = c->unread ? "ArtworkDB cannot be read" : read_index(c, &x);
        c->unread |= x.in.error == IO_ERROR;
        disk_close(&file);
        drop(c, x.in.block);
    }
    if (c->there && now == OPEN_MISSING && !c->why && disk_rename(old_path, index_path)) {
        c->why = "the backup of ArtworkDB cannot be put back";
        c->unread = 1;
    }
    if (c->why) {
        return c->state;
    }
    c->first = c->next;
    c->old = c->count;
    return c->state = COVERS_READY;
}

/* ---- Pixels ---- */

/* One size out of the rows of the large one. */
static void small_row(void *handle, uint32_t y, const unsigned char *rgb)
{
    struct cover_size *s = handle;
    uint16_t *out = (uint16_t *)s->pixels + y * s->width;
    for (uint32_t x = 0; x < s->width; x++, rgb += 3) {
        /* Rounded to 5, 6 and 5 bits. */
        out[x] = (uint16_t)((rgb[0] * 249u + 1014) >> 11 << 11 | (rgb[1] * 253u + 505) >> 10 << 5 |
                            (rgb[2] * 249u + 1014) >> 11);
    }
}

/* The size that has the pixels of both 1055 and 1068, or COVER_SIZES. */
static int middle_size(const struct covers *c)
{
    return c->sizes[SIZE_1055].there ? SIZE_1055 : c->sizes[SIZE_1068].there ? SIZE_1068 : COVER_SIZES;
}

static void middle_row(void *handle, uint32_t y, const unsigned char *rgb)
{
    struct covers *c = handle;
    small_row(&c->sizes[middle_size(c)], y, rgb);
    if (c->sizes[SIZE_1061].there) {
        scale_row(&c->scale[SIZE_1061], rgb);
    }
}

static void every_size(struct covers *c, const unsigned char *rgb)
{
    int middle = middle_size(c);
    if (c->sizes[SIZE_1060].there) {
        small_row(&c->sizes[SIZE_1060], c->rows, rgb);
    }
    if (middle < COVER_SIZES) {
        scale_row(&c->scale[middle], rgb);
    } else if (c->sizes[SIZE_1061].there) {
        scale_row(&c->scale[SIZE_1061], rgb);
    }
    c->rows++;
}

static void large_row(void *handle, uint32_t y, const unsigned char *rgb)
{
    struct covers *c = handle;
    static const unsigned char black[SIDE * 3];
    while (c->rows < y) {
        every_size(c, black);
    }
    if (rgb) {
        every_size(c, rgb);
    }
}

static int sized(void *handle, uint32_t width, uint32_t height)
{
    struct covers *c = handle;
    unsigned char *memory = c->scratch;
    struct scale *large = &c->scale[COVER_SIZES];
    c->rows = 0;
    scale_begin(large, memory, width, height, SIDE, SIDE, 0);
    large->handle = c;
    large->row = large_row;
    memory += scale_bytes(SIDE);
    for (int i = 0; i < COVER_SIZES; i++) {
        struct cover_size *s = &c->sizes[i];
        s->pixels = s->there ? c->batch : NULL;
        for (int j = 0; j < i && s->pixels; j++) {
            s->pixels += c->sizes[j].there ? c->sizes[j].bytes * c->room : 0;
        }
        s->pixels += s->pixels ? c->waiting * s->bytes : 0;
        /* The smallest one comes out of the middle one. */
        int middle = middle_size(c), first = i != SIZE_1061 || middle == COVER_SIZES;
        const struct cover_size *from = first ? &c->sizes[SIZE_1060] : &c->sizes[middle];
        scale_begin(&c->scale[i], memory, from->width, from->height, s->width, s->height, 1);
        c->scale[i].handle = i == middle ? (void *)c : s;
        c->scale[i].row = i == middle ? middle_row : small_row;
        memory += scale_bytes(s->width);
    }
    return 0;
}

static void picture_row(void *handle, const unsigned char *rgb)
{
    scale_row(&((struct covers *)handle)->scale[COVER_SIZES], rgb);
}

/* ---- Files with the pixels ---- */

static void file_path(char *out, uint32_t size, uint32_t id, uint32_t number)
{
    rv_format(out, size, ARTWORK "F%lu_%lu.ithmb", (unsigned long)id, (unsigned long)number);
}

static void close_files(struct covers *c)
{
    for (int i = 0; i < COVER_SIZES; i++) {
        disk_close(&c->sizes[i].file);
    }
    c->in_file = 0;
}

static int write_batch(struct covers *c)
{
    const unsigned char *from = c->batch;
    uint32_t start = c->next - c->waiting - c->in_file;
    if (!c->waiting) {
        return 0;
    }
    for (int i = 0; i < COVER_SIZES; i++) {
        struct cover_size *s = &c->sizes[i];
        if (!s->there) {
            continue;
        }
        if (!c->in_file) {
            char path[64];
            file_path(path, sizeof path, s->id, start);
            /* What an interrupted import left. No index names it. */
            if (disk_there(path) == OPENED && disk_delete(path)) {
                return 1;
            }
            if (disk_create(&s->file, path) != OPENED) {
                return 1;
            }
        }
        struct file_out out = disk_out(&s->file);
        if (out.write(out.handle, c->in_file * s->bytes, from, c->waiting * s->bytes)) {
            return 1;
        }
        from += s->bytes * c->room;
    }
    c->in_file += c->waiting;
    c->waiting = 0;
    if (c->in_file + c->room > COVERS_IN_FILE) {
        close_files(c);
    }
    return 0;
}

static int prepare(struct covers *c)
{
    uint32_t each = 0, scratch = scale_bytes(SIDE);
    if (c->batch) {
        return 0;
    }
    for (int i = 0; i < COVER_SIZES; i++) {
        each += c->sizes[i].there ? c->sizes[i].bytes : 0;
        scratch += scale_bytes(c->sizes[i].width);
    }
    if (!c->scratch) {
        c->scratch = get(c, scratch);
    }
    /* The disk takes about as long for one cover as for several. */
    for (c->room = COVERS_AT_ONCE; c->scratch && c->room; c->room /= 2) {
        c->batch = get(c, each * c->room);
        if (c->batch) {
            return disk_folder("/iPod_Control/Artwork");
        }
    }
    return 1;
}

/* ---- The bytes of a picture ---- */

enum cover_kind { KIND_PLAIN, KIND_STREAM, KIND_BASE64 };

struct cover_in {
    struct song song;
    struct stream stream;
    enum cover_kind kind;
    uint32_t at, end;
    uint32_t left; /* KIND_STREAM, KIND_BASE64: of the text */
    unsigned char out[768];
};

static int letter(int c)
{
    return c >= 'A' && c <= 'Z'   ? c - 'A'
           : c >= 'a' && c <= 'z' ? c - 'a' + 26
           : c >= '0' && c <= '9' ? c - '0' + 52
           : c == '+'             ? 62
           : c == '/'             ? 63
                                  : -1;
}

static int more(struct bytes *b)
{
    struct cover_in *in = b->handle;
    uint32_t n = 0;
    if (in->kind == KIND_PLAIN) {
        n = in->end - in->at;
        n = n < TAGS_PEEK ? n : TAGS_PEEK;
        /* Whole windows after the first piece. */
        uint32_t over = (in->at + n) % 512;
        n -= n == TAGS_PEEK && over < n ? over : 0;
        const unsigned char *p = n ? song_peek(&in->song, in->at, n) : NULL;
        if (!p) {
            n = 0;
        }
        b->at = p;
        b->end = p ? p + n : NULL;
        in->at += n;
    } else if (in->kind == KIND_STREAM) {
        for (int c; n < sizeof in->out && (c = stream_get(&in->stream)) >= 0;) {
            in->out[n++] = (unsigned char)c;
        }
    } else {
        while (n + 3 <= sizeof in->out && in->left) {
            uint32_t bits = 0, have = 0;
            while (have < 4 && in->left) {
                int c = stream_get(&in->stream), v = letter(c);
                in->left = c < 0 ? 0 : in->left - 1;
                if (v >= 0) {
                    bits = bits << 6 | (uint32_t)v;
                    have++;
                }
            }
            bits <<= 6 * (4 - have);
            for (uint32_t i = 0; i + 1 < have; i++) {
                in->out[n++] = (unsigned char)(bits >> (16 - 8 * i));
            }
        }
    }
    if (in->kind != KIND_PLAIN) {
        b->at = in->out;
        b->end = in->out + n;
    }
    b->failed = in->song.failed;
    return n != 0;
}

static uint32_t next32(struct bytes *b)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int c = next_byte(b);
        v = v << 8 | (uint32_t)(c < 0 ? 0 : c);
    }
    return v;
}

/* A FLAC picture block up to its image. */
static void skip_block_head(struct bytes *b)
{
    next32(b);
    for (int text = 0; text < 2; text++) {
        for (uint32_t n = next32(b); n && next_byte(b) >= 0; n--) {
        }
    }
    for (int i = 0; i < 5; i++) {
        next32(b);
    }
}

static struct bytes open_picture(struct cover_in *in, const struct source *file, struct tags_work *work,
                                 const struct tags *t)
{
    struct bytes b = {.more = more, .handle = in};
    in->song = (struct song){.in = *file, .window = work->window, .small = work->small};
    in->kind = KIND_PLAIN;
    in->at = t ? t->cover_at : 0;
    in->end = t ? t->cover_at + t->cover_size : file->size;
    if (in->end > file->size || in->end < in->at) {
        in->end = file->size;
    }
    if (t && t->cover == COVER_UNSYNCED) {
        in->kind = KIND_STREAM;
        in->stream = stream_plain(&in->song, in->at, in->end);
        in->stream.kind = STREAM_UNSYNCED;
    } else if (t && t->cover == COVER_OGG) {
        in->kind = KIND_BASE64;
        in->left = t->cover_size;
        in->stream = stream_ogg(&in->song, t->cover_at, 0);
        stream_skip(&in->stream, t->cover_skip);
        skip_block_head(&b);
    }
    return b;
}

static uint32_t hash(uint32_t h, const unsigned char *p, uint32_t n)
{
    while (n--) {
        h = (h ^ *p++) * 16777619;
    }
    return h;
}

/* The size of a picture, its first bytes and some of its middle: enough to
 * tell it from another without reading it. 0 when a read failed. */
static uint32_t print_of(struct cover_in *in, uint32_t *bytes)
{
    uint32_t h = 0x811c9dc5, places[2] = {in->at, in->at + (in->end - in->at) / 2};
    *bytes = in->kind == KIND_PLAIN ? in->end - in->at : in->left ? in->left : in->end - in->at;
    if (in->kind == KIND_BASE64) {
        /* The start of the block holds the size of the image. */
        struct stream s = in->stream;
        for (uint32_t i = 0; i < SAMPLE; i++) {
            int c = stream_get(&s);
            unsigned char b = (unsigned char)c;
            h = c < 0 ? h : hash(h, &b, 1);
        }
        return in->song.failed ? 0 : h | 1;
    }
    for (int i = 0; i < 2; i++) {
        uint32_t n = in->end - places[i];
        n = n < SAMPLE ? n : SAMPLE;
        const unsigned char *p = n ? song_peek(&in->song, places[i], n) : NULL;
        if (!p && n) {
            return 0;
        }
        h = hash(h, p, n);
    }
    return h | 1;
}

enum cover_result covers_take(struct covers *c, const struct source *file, struct tags_work *work,
                              const struct tags *t, uint32_t modified, struct image **out)
{
    uint32_t bytes;
    *out = NULL;
    if (t && t->cover_print && t->cover_print == c->last_print && t->cover_size == c->last_bytes) {
        *out = &c->images[c->last];
        return (*out)->id ? COVER_SET : COVER_BAD;
    }
    struct cover_in *in = get(c, sizeof *in);
    if (!in) {
        return COVER_LATER;
    }
    memset(in, 0, sizeof *in);
    struct bytes b = open_picture(in, file, work, t);
    uint32_t print = print_of(in, &bytes);
    enum cover_result result = COVER_LATER;
    for (uint32_t i = c->count; print && i--;) {
        struct image *image = &c->images[i];
        if (image->print == print && image->bytes == bytes) {
            /* An older copy of a picture file must not count as changed. */
            image->modified = i >= c->old && modified ? modified : image->modified;
            *out = image;
            result = image->id ? COVER_SET : COVER_BAD;
            goto done;
        }
    }
    if (!print) {
        goto done;
    }
    if (prepare(c)) {
        c->failed |= c->batch != NULL;
        goto done;
    }
    struct rows rows = {c, sized, picture_row, SIDE};
    /* The kind is what the bytes say. The name can be wrong. */
    int first = b.at < b.end || b.more(&b) ? *b.at : -1;
    enum picture_result r = first == 0x89   ? png_read(&b, &c->heap, &rows)
                            : first == 0xff ? jpeg_read(&b, &c->heap, &rows)
                                            : PICTURE_BAD;
    if (b.failed || in->song.failed) {
        goto done;
    }
    if (r == PICTURE_MEMORY) {
        goto done;
    }
    struct image *image = add_image(c);
    if (!image) {
        goto done;
    }
    *image = (struct image){.bytes = bytes, .print = print, .modified = modified};
    *out = image;
    result = COVER_BAD;
    if (r == PICTURE_OK) {
        large_row(c, SIDE, NULL); /* the black below */
        if (c->sizes[SIZE_1055].there && c->sizes[SIZE_1068].there) {
            memcpy(c->sizes[SIZE_1068].pixels, c->sizes[SIZE_1055].pixels, c->sizes[SIZE_1055].bytes);
        }
        image->id = c->next++;
        result = COVER_SET;
        c->waiting++;
        if (c->waiting == c->room && write_batch(c)) {
            c->failed = 1;
        }
    }
done:
    drop(c, in);
    if (t && *out) {
        c->last = (uint32_t)(*out - c->images);
        c->last_print = t->cover_print;
        c->last_bytes = t->cover_size;
    }
    return result;
}

/* ---- The new ArtworkDB ---- */

struct index_out {
    struct file_out to;
    unsigned char *block;
    uint32_t held, written, sum;
    int failed;
};

static void flush(struct index_out *o)
{
    if (o->held && !o->failed) {
        o->sum = record_sum(o->sum, o->block, o->held);
        o->failed = o->to.write(o->to.handle, o->written, o->block, o->held);
        o->written += o->held;
        o->held = 0;
    }
}

static void put(struct index_out *o, const void *data, uint32_t n)
{
    const unsigned char *p = data;
    while (n && !o->failed) {
        uint32_t part = WINDOW - o->held;
        part = part < n ? part : n;
        memcpy(o->block + o->held, p, part);
        o->held += part;
        p += part;
        n -= part;
        if (o->held == WINDOW) {
            flush(o);
        }
    }
}

static void record(unsigned char *b, const char *tag, uint32_t bytes, uint32_t head, uint32_t size)
{
    memset(b, 0, bytes);
    memcpy(b, tag, 4);
    put_word(b + 4, head);
    put_word(b + 8, size);
}

static uint32_t sizes_there(const struct covers *c)
{
    uint32_t n = 0;
    for (int i = 0; i < COVER_SIZES; i++) {
        n += c->sizes[i].there;
    }
    return n;
}

/* The first image in the file that holds this one. */
static uint32_t file_of(const struct covers *c, uint32_t id)
{
    uint32_t each = COVERS_IN_FILE - COVERS_IN_FILE % c->room;
    return id - (id - c->first) % each;
}

/* The record with ":F1060_100.ithmb", in whole words. */
static uint32_t name_bytes(uint32_t number)
{
    uint32_t n = 14;
    for (; number > 9; number /= 10) {
        n++;
    }
    return (36 + 2 * n + 3) & ~3u;
}

static uint32_t image_bytes(const struct covers *c, uint32_t id)
{
    return IMAGE + sizes_there(c) * (24 + 76 + name_bytes(file_of(c, id))) + LAST;
}

static void put_image(const struct covers *c, struct index_out *o, const struct image *image)
{
    unsigned char b[IMAGE];
    uint32_t file = file_of(c, image->id), place = image->id - file, named = name_bytes(file);
    record(b, "mhii", IMAGE, IMAGE, image_bytes(c, image->id));
    put_word(b + 12, sizes_there(c) + 1);
    put_word(b + 16, image->id);
    put_word(b + 20, image->song[0]);
    put_word(b + 24, image->song[1]);
    put_word(b + 0x30, image->bytes);
    put_word(b + 0x88, MARK);
    put_word(b + 0x8c, image->print);
    put_word(b + 0x90, image->modified);
    put(o, b, IMAGE);
    for (int i = 0; i < COVER_SIZES; i++) {
        const struct cover_size *s = &c->sizes[i];
        char name[64];
        if (!s->there) {
            continue;
        }
        record(b, "mhod", 24, 24, 24 + 76 + named);
        put_word(b + 12, 2);
        put(o, b, 24);
        record(b, "mhni", 76, 76, 76 + named);
        put_word(b + 12, 1);
        put_word(b + 16, s->id);
        put_word(b + 20, place * s->bytes);
        put_word(b + 24, s->bytes);
        put_word(b + 32, s->height | (uint32_t)s->width << 16);
        put_word(b + 40, s->bytes);
        put(o, b, 76);
        file_path(name, sizeof name, s->id, file);
        const char *text = name + sizeof ARTWORK - 2; /* with the last slash */
        uint32_t n = (uint32_t)strlen(text);
        record(b, "mhod", named, 24, named);
        put_word(b + 12, 3);
        put_word(b + 24, n * 2);
        put_word(b + 28, 2);
        for (uint32_t k = 0; k < n; k++) {
            b[36 + 2 * k] = (unsigned char)(k ? text[k] : ':');
        }
        put(o, b, named);
    }
    record(b, "mhod", LAST, 24, LAST);
    put_word(b + 12, 6);
    memcpy(b + 24, "mhaf", 4);
    put_word(b + 28, PART);
    put_word(b + 32, 0x3c);
    put(o, b, LAST);
}

static void copy(struct index *x, struct index_out *o, uint32_t at, uint32_t end)
{
    while (at < end && !o->failed) {
        uint32_t n = end - at < BLOCK_BYTES ? end - at : BLOCK_BYTES;
        const unsigned char *p = record_view(&x->in, at, n, end);
        if (!p) {
            o->failed = 1;
            return;
        }
        put(o, p, n);
        at += n;
    }
}

/* The head of a record with a new size or count, and the next ID. */
static void copy_head(struct index *x, struct index_out *o, uint32_t at, uint32_t size, uint32_t next)
{
    unsigned char b[HEAD];
    const unsigned char *p = record_view(&x->in, at, 12, x->in.file.size);
    uint32_t n = p ? word(p + 4) : 0, held = n < HEAD ? n : HEAD;
    p = p ? record_view(&x->in, at, held, x->in.file.size) : NULL;
    if (!p) {
        o->failed = 1;
        return;
    }
    memcpy(b, p, held);
    put_word(b + 8, size);
    if (next) {
        put_word(b + 0x1c, next);
    }
    put(o, b, held);
    copy(x, o, at + held, at + n);
}

static void extend(struct covers *c, struct index *x, struct index_out *o, uint32_t added, uint32_t bytes)
{
    uint32_t heads[3] = {0, c->part, c->list}, sizes[3] = {0}, values[3] = {0};
    for (int i = 0; i < 3; i++) {
        const unsigned char *p = record_view(&x->in, heads[i], 12, x->in.file.size);
        if (!p) {
            o->failed = 1;
            return;
        }
        sizes[i] = word(p + 4);
        values[i] = word(p + 8);
    }
    copy_head(x, o, 0, values[0] + bytes, c->next);
    copy(x, o, sizes[0], c->part);
    copy_head(x, o, c->part, values[1] + bytes, 0);
    copy_head(x, o, c->list, values[2] + added, 0);
    copy(x, o, c->list + sizes[2], c->list_end);
    for (uint32_t i = c->old; i < c->count; i++) {
        if (c->images[i].id) {
            put_image(c, o, &c->images[i]);
        }
    }
    copy(x, o, c->list_end, x->in.file.size);
}

static void create(struct covers *c, struct index_out *o, uint32_t added, uint32_t bytes)
{
    static const char lists[3][5] = {"mhli", "mhla", "mhlf"};
    unsigned char b[HEAD];
    uint32_t sizes = sizes_there(c),
             parts[3] = {PART + LIST + bytes, PART + LIST, PART + LIST + sizes * FORMAT};
    record(b, "mhfd", HEAD, HEAD, HEAD + parts[0] + parts[1] + parts[2]);
    put_word(b + 0x10, 6);
    put_word(b + 0x14, 3);
    put_word(b + 0x1c, c->next);
    put_word(b + 0x30, 2);
    put(o, b, HEAD);
    for (uint32_t i = 0; i < 3; i++) {
        record(b, "mhsd", PART, PART, parts[i]);
        put_word(b + 12, i + 1);
        put(o, b, PART);
        record(b, lists[i], LIST, LIST, i == 0 ? added : i == 2 ? sizes : 0);
        put(o, b, LIST);
        for (uint32_t k = 0; i == 0 && k < c->count; k++) {
            if (c->images[k].id) {
                put_image(c, o, &c->images[k]);
            }
        }
        for (int k = 0; i == 2 && k < COVER_SIZES; k++) {
            if (c->sizes[k].there) {
                record(b, "mhif", FORMAT, FORMAT, FORMAT);
                put_word(b + 16, c->sizes[k].id);
                put_word(b + 20, c->sizes[k].bytes);
                put(o, b, FORMAT);
            }
        }
    }
}

/* What the disk gives back. */
static int same(const struct source *in, unsigned char *block, uint32_t sum)
{
    for (int tries = 0; tries < 2; tries++) {
        uint32_t now = 1, at = 0;
        for (uint32_t n; at < in->size; at += n) {
            n = in->size - at < WINDOW ? in->size - at : WINDOW;
            if (in->read(in->handle, at, block, n)) {
                break;
            }
            now = record_sum(now, block, n);
        }
        if (at == in->size && now == sum) {
            return 1;
        }
    }
    return 0;
}

static int write_index(struct covers *c, uint32_t added)
{
    uint32_t bytes = 0;
    struct index x = {0};
    struct disk_file from = {0}, to = {0};
    struct index_out o = {.block = get(c, WINDOW), .sum = 1};
    int failed = !o.block || (c->there && open_index(c, index_path, &x, &from));
    for (uint32_t i = 0; i < added; i++) {
        bytes += image_bytes(c, c->first + i);
    }
    if (!failed && disk_there(new_path) == OPENED) {
        failed = disk_delete(new_path);
    }
    if (!failed && disk_create(&to, new_path) == OPENED) {
        o.to = disk_out(&to);
        if (c->there) {
            extend(c, &x, &o, added, bytes);
        } else {
            create(c, &o, added, bytes);
        }
        flush(&o);
        struct source in = disk_source(&to);
        failed = o.failed || in.size != o.written || !same(&in, o.block, o.sum);
    } else {
        failed = 1;
    }
    disk_close(&to);
    disk_close(&from);
    drop(c, x.in.block);
    drop(c, o.block);
    return failed;
}

static int swap(const struct covers *c)
{
    disk_settle();
    if (c->there &&
        ((disk_there(old_path) == OPENED && disk_delete(old_path)) || disk_rename(index_path, old_path))) {
        return 1;
    }
    if (!disk_rename(new_path, index_path)) {
        return 0;
    }
    if (c->there) {
        disk_rename(old_path, index_path);
    }
    return 1;
}

int covers_finish(struct covers *c)
{
    uint32_t added = c->next - c->first;
    if (c->state != COVERS_READY || !added) {
        return c->failed;
    }
    if (c->failed || write_batch(c)) {
        return c->failed = 1;
    }
    close_files(c);
    if (write_index(c, added) || swap(c)) {
        c->failed = 1;
        return 1;
    }
    c->added = added;
    c->first = c->next;
    return 0;
}

void covers_close(struct covers *c)
{
    close_files(c);
    if (c->state == COVERS_READY && c->first != c->next) {
        uint32_t each = c->room ? COVERS_IN_FILE - COVERS_IN_FILE % c->room : COVERS_IN_FILE;
        for (uint32_t start = c->first; start < c->next; start += each) {
            for (int i = 0; i < COVER_SIZES; i++) {
                char path[64];
                file_path(path, sizeof path, c->sizes[i].id, start);
                if (c->sizes[i].there && disk_there(path) == OPENED) {
                    disk_delete(path);
                }
            }
        }
        if (disk_there(new_path) == OPENED) {
            disk_delete(new_path);
        }
    }
    drop(c, c->images);
    drop(c, c->batch);
    drop(c, c->scratch);
    struct heap heap = c->heap;
    memset(c, 0, sizeof *c);
    c->heap = heap;
}
