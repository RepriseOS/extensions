/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_folder.h"
#include "ext.h"
#include "look.h"
#include "pixel.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "rvt.h"
#include "theme.h"
#include <stddef.h>

/* Files read from the folder. A family can have a file for each weight. */
#define FILES 128
#define FILES_AT_ONCE 16
#define LIST_KEPT_MS 2000
/* The folder waits for the screen to slide in, as Apple lists about 60 files a
 * second. Each file leaves the wheel time: a hard disk takes about 60 ms. */
#define FOLDER_MS 500
#define NEXT_FILE_MS 20
#define ITALIC_COST 10000
#define WIDTH_COST 1000

/* The highest glyph count themes/rvt/fonts.py lets into a theme: the indices
 * of Helvetica's glyphs follow the font's, and Scripts' start at 0x6000. */
#define GLYPHS_MAX 16384
#define HEAD_MAGIC 0x5f0f3cf5u

#define TAG(a, b, c, d)                                                                \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

struct font_file {
    char name[FONT_FILE_NAME_BYTES];
    char family[RVT_NAME_BYTES]; /* the file name when it is not usable */
    uint16_t weight, width;
    uint8_t italic, usable;
};

/* A row of the list: a family's regular and bold file, by their numbers. */
struct entry {
    uint8_t regular, bold; /* the same for a family without a bold file */
};

/* The chosen font as its setting holds it: the family's name, NUL and the
 * source, NUL. */
static char own_name[RVT_NAME_BYTES];
static char own_source[FONT_SOURCE_BYTES];
_Static_assert(sizeof own_name + sizeof own_source <= 255, "fits a setting");

static struct font_file *files;
static uint32_t file_count, file_capacity;
static struct entry entries[FONTS_LISTED];
static uint32_t entry_count;
static int current = -1; /* the chosen font's entry, -1 when it is not listed */
static int listing;      /* the folder is being read, or was */
static uint32_t read_count;
static struct rv_timer *reading; /* the next file waits */
static struct rv_timer *going;   /* the closed screen's list waits to go */

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static int compare_names(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b))
        a++, b++;
    return (int)(uint8_t)lower(*a) - (int)(uint8_t)lower(*b);
}

static int ends_in(const char *name, const char *suffix)
{
    size_t n = strlen(name), s = strlen(suffix);
    return n > s && !compare_names(name + n - s, suffix);
}

/* Font files, those of kinds the iPod cannot open too: their rows say so. A
 * Mac leaves files that start with "._" beside the ones it copies. */
static int font_named(const char *name)
{
    static const char *const suffixes[] = {".ttf", ".otf",  ".ttc",
                                           ".otc", ".woff", ".woff2"};
    for (uint32_t i = 0; name[0] != '.' && i < RV_COUNT(suffixes); i++)
        if (ends_in(name, suffixes[i]))
            return 1;
    return 0;
}

/* Room for FILES_AT_ONCE more files; 0 at FILES of them and without memory. */
static int files_grow(void)
{
    struct font_file *more = NULL;
    if (file_capacity < FILES)
        more = rv_alloc(self, (file_capacity + FILES_AT_ONCE) * sizeof *more);
    if (!more)
        return 0;
    if (files) {
        memcpy(more, files, file_count * sizeof *more);
        rv_free(self, files);
    }
    files = more;
    file_capacity += FILES_AT_ONCE;
    return 1;
}

static int collect_file(const char *name, int is_folder, void *left_out)
{
    if (is_folder || !font_named(name))
        return 1;
    if (file_count == file_capacity && !files_grow()) {
        ++*(uint32_t *)left_out;
        return 1;
    }
    struct font_file *f = &files[file_count++];
    memset(f, 0, sizeof *f);
    /* A name cut short opens nothing, and its row shows the start of it. */
    rv_copy_utf8(f->name, sizeof f->name, name);
    return 1;
}

/* `bytes` of `file` from `offset`. */
static int read_at(struct rv_file *file, uint32_t offset, void *out, uint32_t bytes)
{
    return rv_file_seek(self, file, offset) == RV_OK && read_exact(file, out, bytes);
}

struct table {
    uint32_t offset, bytes;
};

/* The table `tag` of the directory in `buffer`; no bytes without it. */
static struct table table_find(const uint8_t *buffer, uint32_t tag)
{
    struct table none = {0, 0};
    for (uint32_t n = be16(buffer + 4), at = 12; n; n--, at += 16)
        if (be32(buffer + at) == tag)
            return (struct table){be32(buffer + at + 8), be32(buffer + at + 12)};
    return none;
}

/* Whether the cmap has a Unicode subtable FreeType reads: format 4 or 12. */
static int maps_unicode(struct rv_file *file, struct table cmap)
{
    uint8_t record[8];
    if (cmap.bytes < 4 || !read_at(file, cmap.offset, record, 4))
        return 0;
    uint32_t count = be16(record + 2);
    for (uint32_t i = 0; i < count && 12 + 8 * i <= cmap.bytes; i++) {
        if (!read_at(file, cmap.offset + 4 + 8 * i, record, 8))
            return 0;
        uint32_t platform = be16(record), encoding = be16(record + 2);
        uint32_t offset = be32(record + 4);
        if (platform && !(platform == 3 && (encoding == 1 || encoding == 10)))
            continue;
        if (offset + 2 > cmap.bytes || !read_at(file, cmap.offset + offset, record, 2))
            return 0;
        uint32_t format = be16(record);
        if (format == 4 || format == 12)
            return 1;
    }
    return 0;
}

/* How good a name record is for the list: the family over all weights before
 * the one that may name a weight too, Windows' names in English before other
 * languages and the Mac's; 0 for other records. */
static int name_rank(const uint8_t *record)
{
    uint32_t platform = be16(record), encoding = be16(record + 2);
    uint32_t language = be16(record + 4), id = be16(record + 6);
    int whole = id == 16;
    if (!whole && id != 1)
        return 0;
    if (platform == 3 && encoding <= 1)
        return (language == 0x409 ? 5 : 3) + whole;
    return platform == 1 && !encoding ? 1 + whole : 0;
}

/* A character in UTF-8 at the end of `out` when it fits with the NUL. */
static uint32_t put(char *out, uint32_t n, uint32_t c)
{
    uint32_t bytes = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
    if (n + bytes >= RVT_NAME_BYTES)
        return RVT_NAME_BYTES;
    if (bytes == 1) {
        out[n++] = (char)c;
    } else {
        if (bytes == 3)
            out[n++] = (char)(0xe0 | c >> 12);
        out[n++] =
            (char)((bytes == 3 ? 0x80 : 0xc0) | (c >> 6 & (bytes == 3 ? 63 : 31)));
        out[n++] = (char)(0x80 | (c & 63));
    }
    return n;
}

/* The family's name from the name table. `buffer` holds RVT_HEADER_MAX_BYTES. */
static int family_read(struct rv_file *file, struct table names, uint8_t *buffer,
                       char *out)
{
    enum { RECORD = 12, AT_ONCE = RVT_HEADER_MAX_BYTES / RECORD };

    uint8_t best[RECORD];
    int rank = 0;
    memset(out, 0, RVT_NAME_BYTES);
    if (names.bytes < 6 || !read_at(file, names.offset, buffer, 6))
        return 0;
    uint32_t count = be16(buffer + 2), strings = be16(buffer + 4);
    if (6 + count * RECORD > names.bytes)
        return 0;
    for (uint32_t i = 0; i < count; i += AT_ONCE) {
        uint32_t n = count - i < AT_ONCE ? count - i : AT_ONCE;
        if (!read_at(file, names.offset + 6 + i * RECORD, buffer, n * RECORD))
            return 0;
        for (uint32_t r = 0; r < n; r++)
            if (name_rank(buffer + r * RECORD) > rank) {
                rank = name_rank(buffer + r * RECORD);
                memcpy(best, buffer + r * RECORD, RECORD);
            }
    }
    if (!rank)
        return 0;
    uint32_t unit = be16(best) == 3 ? 2 : 1, n = 0;
    uint32_t bytes = be16(best + 8), offset = strings + be16(best + 10);
    if (offset + bytes > names.bytes)
        return 0;
    if (bytes > RVT_NAME_BYTES * 2)
        bytes = RVT_NAME_BYTES * 2;
    if (!read_at(file, names.offset + offset, buffer, bytes))
        return 0;
    for (uint32_t i = 0; i + unit <= bytes && n < RVT_NAME_BYTES; i += unit) {
        uint32_t c = unit == 2 ? be16(buffer + i) : buffer[i];
        /* Halves of a pair and the Mac's letters past ASCII are left out. */
        if (c >= 32 && c != 127 && (c & 0xf800) != 0xd800 && (unit == 2 || c < 127))
            n = put(out, n, c);
    }
    return out[0] != 0;
}

int font_family_read(struct rv_file *file, uint32_t offset, uint8_t *buffer, char *out)
{
    uint32_t got = 0;
    if (rv_file_seek(self, file, offset) != RV_OK ||
        rv_file_read(self, file, buffer, RVT_HEADER_MAX_BYTES, &got) != RV_OK ||
        got < 12 || 12 + 16 * be16(buffer + 4) > got)
        return 0;
    struct table names = table_find(buffer, TAG('n', 'a', 'm', 'e'));
    names.offset += offset;
    return family_read(file, names, buffer, out);
}

/* What `file` is to the list, or why the iPod cannot use it: the checks of
 * themes/rvt/fonts.py on what decides whether FreeType opens the font. */
static const char *font_read(struct rv_file *file, uint8_t *buffer, struct font_file *f)
{
    static const uint32_t bitmaps[] = {TAG('E', 'B', 'D', 'T'), TAG('E', 'B', 'L', 'C'),
                                       TAG('b', 'd', 'a', 't'),
                                       TAG('b', 'l', 'o', 'c')};
    static const uint32_t needed[] = {TAG('h', 'h', 'e', 'a'), TAG('h', 'm', 't', 'x')};
    struct section place;
    uint8_t field[64];
    int placed = font_place_whole(file, buffer, &place);
    uint32_t kind = placed ? be32(buffer) : 0;
    if (kind != 0x00010000 && kind != TAG('t', 'r', 'u', 'e') &&
        kind != TAG('O', 'T', 'T', 'O'))
        return "is not one whole TrueType or OpenType font of at most 4 MiB";
    for (uint32_t i = 0; i < RV_COUNT(bitmaps); i++)
        if (table_find(buffer, bitmaps[i]).bytes)
            return "has embedded bitmaps";
    for (uint32_t i = 0; i < RV_COUNT(needed); i++)
        if (!table_find(buffer, needed[i]).bytes)
            return "lacks a table";
    if (!table_find(buffer, TAG('C', 'F', 'F', ' ')).bytes &&
        (!table_find(buffer, TAG('g', 'l', 'y', 'f')).bytes ||
         !table_find(buffer, TAG('l', 'o', 'c', 'a')).bytes))
        return "has no outlines the iPod reads";
    struct table head = table_find(buffer, TAG('h', 'e', 'a', 'd'));
    struct table maxp = table_find(buffer, TAG('m', 'a', 'x', 'p'));
    struct table os2 = table_find(buffer, TAG('O', 'S', '/', '2'));
    struct table cmap = table_find(buffer, TAG('c', 'm', 'a', 'p'));
    struct table names = table_find(buffer, TAG('n', 'a', 'm', 'e'));
    if (head.bytes < 54 || !read_at(file, head.offset, field, 54) ||
        be32(field + 12) != HEAD_MAGIC || be16(field + 18) < 16 ||
        be16(field + 18) > 16384)
        return "has a damaged head table";
    uint32_t style = be16(field + 44);
    f->weight = style & 1 ? 700 : 400;
    f->italic = style >> 1 & 1;
    f->width = 5;
    if (maxp.bytes < 6 || !read_at(file, maxp.offset, field, 6))
        return "has a damaged maxp table";
    if (be16(field + 4) > GLYPHS_MAX)
        return "has more than 16,384 glyphs";
    if (os2.bytes >= sizeof field && read_at(file, os2.offset, field, sizeof field)) {
        uint32_t weight = be16(field + 4), width = be16(field + 6);
        /* Old fonts count weights from 1 to 9. */
        if (weight && weight < 10)
            weight *= 100;
        if (weight && weight <= 1000 && !(style & 1 && weight < 600))
            f->weight = (uint16_t)weight;
        if (width && width < 10)
            f->width = (uint16_t)width;
        f->italic |= be16(field + 62) & 1;
    }
    if (!maps_unicode(file, cmap))
        return "has no Unicode characters";
    if (!family_read(file, names, buffer, f->family))
        return "has no family name";
    return NULL;
}

static void file_read(struct font_file *f, uint8_t *buffer)
{
    struct rv_file *file;
    const char *problem = "does not open";
    if (font_folder_open(f->name, strlen(f->name), &file)) {
        problem = font_read(file, buffer, f);
        rv_file_close(self, file);
    }
    f->usable = !problem;
    if (problem) {
        rv_log_warn(self, "font %s %s", f->name, problem);
        rv_copy_utf8(f->family, sizeof f->family, f->name);
    }
}

static int file_order(const struct font_file *a, const struct font_file *b)
{
    int order = b->usable - a->usable;
    if (!order)
        order = compare_names(a->family, b->family);
    return order ? order : compare_names(a->name, b->name);
}

static void files_sort(void)
{
    for (uint32_t i = 1; i < file_count; i++) {
        struct font_file f = files[i];
        uint32_t at = i;
        while (at && file_order(&files[at - 1], &f) > 0)
            at--;
        memmove(files + at + 1, files + at, (i - at) * sizeof *files);
        files[at] = f;
    }
}

static uint32_t distance(const struct font_file *f, int weight)
{
    int off = f->weight - weight, wide = f->width - 5;
    return (uint32_t)(off < 0 ? -off : off) +
           (uint32_t)(wide < 0 ? -wide : wide) * WIDTH_COST + f->italic * ITALIC_COST;
}

/* The upright file of normal width nearest to weight 400 of the files
 * [first, end) of a family, and the one nearest to 700 in the same style. */
static struct entry family_entry(uint32_t first, uint32_t end)
{
    uint32_t regular = first, bold = end;
    for (uint32_t i = first; i < end; i++)
        if (distance(&files[i], 400) < distance(&files[regular], 400))
            regular = i;
    for (uint32_t i = first; i < end; i++) {
        const struct font_file *f = &files[i], *r = &files[regular];
        if (f->weight >= 600 && f->weight > r->weight && f->italic == r->italic &&
            f->width == r->width &&
            (bold == end || distance(f, 700) < distance(&files[bold], 700)))
            bold = i;
    }
    return (struct entry){(uint8_t)regular, (uint8_t)(bold == end ? regular : bold)};
}

/* "/" and the regular file's name, "/" and the bold one's: no file name has a
 * "/". Nothing follows the second "/" without a bold file. */
static void source_of(const struct entry *e, char *out)
{
    const char *bold = e->bold == e->regular ? "" : files[e->bold].name;
    memset(out, 0, FONT_SOURCE_BYTES);
    rv_format(out, FONT_SOURCE_BYTES, "/%s/%s", files[e->regular].name, bold);
}

/* The chosen font into its setting; 0 when that fails. */
static int own_store(void)
{
    uint8_t data[sizeof own_name + sizeof own_source];
    uint32_t name = (uint32_t)strlen(own_name) + 1;
    uint32_t source = (uint32_t)strlen(own_source) + 1;
    if (!own_source[0])
        return rv_setting_write(self, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, "", 0) ==
               RV_OK;
    memcpy(data, own_name, name);
    memcpy(data + name, own_source, source);
    return rv_setting_write(self, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, data,
                            name + source) == RV_OK;
}

void font_own_load(void)
{
    char data[sizeof own_name + sizeof own_source + 1];
    memset(own_name, 0, sizeof own_name);
    memset(own_source, 0, sizeof own_source);
    memset(data, 0, sizeof data);
    rv_setting_read(self, KEY_FONT_FILES, data, sizeof data - 1);
    size_t name = strlen(data);
    if (!name || name >= sizeof own_name || data[name + 1] != '/' ||
        strlen(data + name + 1) >= sizeof own_source)
        return;
    memcpy(own_name, data, name);
    memcpy(own_source, data + name + 1, strlen(data + name + 1));
}

const char *font_own_source(void)
{
    return own_source;
}

void font_own_forget(void)
{
    current = -1;
    if (!own_source[0])
        return;
    memset(own_name, 0, sizeof own_name);
    memset(own_source, 0, sizeof own_source);
    own_store();
}

/* The chosen font's entry by its regular file. A bold file that came since is
 * taken over and drawn. One that is gone stays chosen and returns with its
 * file; the regular one stands in. */
static void current_find(void)
{
    char source[FONT_SOURCE_BYTES];
    for (uint32_t i = 0; own_source[0] && i < entry_count; i++) {
        const struct entry *e = &entries[i];
        uint32_t n = (uint32_t)strlen(files[e->regular].name) + 2;
        source_of(e, source);
        if (!files[e->regular].usable || memcmp(source, own_source, n))
            continue;
        current = (int)i;
        if (e->bold != e->regular && strcmp(source, own_source)) {
            memcpy(own_source, source, sizeof own_source);
            own_store();
            look_font();
        }
        return;
    }
}

/* The files that were read become the list. */
static void families_list(void)
{
    file_count = read_count; /* fewer without memory for the timer */
    files_sort();
    for (uint32_t i = 0, end; i < file_count; i = end) {
        for (end = i + 1; files[i].usable && end < file_count && files[end].usable &&
                          !compare_names(files[i].family, files[end].family);)
            end++;
        if (entry_count == FONTS_LISTED) {
            rv_log_warn(self, "more than %u fonts, the rest is left out", FONTS_LISTED);
            break;
        }
        entries[entry_count++] = family_entry(i, end);
    }
    current_find();
    rv_ui_refresh(self, "font");
}

/* One file at a time, so the screen stays usable on a hard disk. */
static void read_next(void *arg)
{
    uint8_t buffer[RVT_HEADER_MAX_BYTES];
    (void)arg;
    reading = NULL;
    if (read_count < file_count)
        file_read(&files[read_count++], buffer);
    if (read_count < file_count)
        reading = rv_timer_start(self, NEXT_FILE_MS, read_next, NULL);
    if (!reading)
        families_list();
}

static void folder_read(void *arg)
{
    uint32_t left_out = 0;
    rv_file_list(self, "content:" FONT_FOLDER, collect_file, &left_out);
    if (left_out)
        rv_log_warn(self, "%u font files are left out after the first %u",
                    (unsigned)left_out, (unsigned)file_count);
    read_next(arg);
}

/* The entry of value `value` from FONT_FOUND on, the chosen font's left out
 * as FONT_OWN stands for it; NULL past the last. */
static const struct entry *found(uint32_t value)
{
    uint32_t at = value - FONT_FOUND;
    if (current >= 0 && at >= (uint32_t)current)
        at++;
    return at < entry_count ? &entries[at] : NULL;
}

int font_folder_has(uint32_t value)
{
    if (value == FONT_OWN)
        return own_source[0] != 0;
    return found(value) != NULL;
}

const char *font_folder_name(uint32_t value)
{
    if (value == FONT_OWN)
        return own_name;
    const struct entry *e = found(value);
    return e ? files[e->regular].family : "";
}

int font_folder_usable(uint32_t value)
{
    const struct entry *e = value == FONT_OWN ? NULL : found(value);
    return value == FONT_OWN || (e && files[e->regular].usable);
}

int font_folder_choose(uint32_t value)
{
    const struct entry *e = found(value);
    if (!e || !files[e->regular].usable)
        return 0;
    memcpy(own_name, files[e->regular].family, sizeof own_name);
    source_of(e, own_source);
    current = (int)(e - entries);
    if (own_store())
        return 1;
    /* The setting still has the font before. */
    current = -1;
    font_own_load();
    current_find();
    return 0;
}

void font_folder_drop(void)
{
    rv_timer_stop(self, &going);
    rv_timer_stop(self, &reading);
    if (files)
        rv_free(self, files);
    files = NULL;
    file_count = file_capacity = read_count = entry_count = 0;
    current = -1;
    listing = 0;
}

static void idle(void *arg)
{
    (void)arg;
    going = NULL;
    font_folder_drop();
}

void font_folder_opened(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_stop(self, &going);
    if (!listing)
        reading = rv_timer_start(self, FOLDER_MS, folder_read, NULL);
    listing = 1;
}

void font_folder_restart(void)
{
    int open = listing && !going;
    font_folder_drop();
    if (open)
        font_folder_opened(NULL);
}

void font_folder_released(const struct rv_context *ctx)
{
    (void)ctx;
    if (!going)
        going = rv_timer_start(self, LIST_KEPT_MS, idle, NULL);
}
