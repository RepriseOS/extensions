/* SPDX-License-Identifier: GPL-3.0-only */

/* font_folder.c and the Font screen of font_setting.c over font files made here: which files are fonts, how they
 * group into families, which one a family draws with, how the list's values
 * stand for them, and that the chosen one is kept by its file names. */

#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "firmware_crc.h"
#include "../font_place.c"
#include "../font_source.c"
#include "../font_folder.c"
#include "../font_setting.c"

rv_extension_handle self;
const struct main_service *main_module;

/* The folder module; there is no other. */
static int folder_loaded, folder_fails;

const void *part(unsigned module, int wanted)
{
    static const struct folder_service service = {
        font_folder_read, font_folder_forget, font_folder_family,
        font_folder_take, font_folder_find,   font_theme_name};
    if (module != FOLDER_MODULE)
        return NULL;
    folder_loaded |= wanted && !folder_fails;
    return folder_loaded ? &service : NULL;
}

static int fonts_borrowed; /* for the open Font screen */

const void *part_borrow(unsigned module)
{
    fonts_borrowed |= module == FONTS_MODULE;
    return NULL;
}

void part_return(unsigned module)
{
    fonts_borrowed &= module != FONTS_MODULE;
}

void rv_module_unload(rv_extension_handle s, uint32_t module)
{
    (void)s;
    assert(module == FOLDER_MODULE && folder_loaded && !files);
    folder_loaded = 0;
}

const struct themed_service *themed_load(void)
{
    return NULL;
}

const struct look *look_active(void)
{
    static const struct look look;
    return &look;
}

const char *look_problem(enum look_pane pane)
{
    (void)pane;
    return NULL;
}

int32_t rv_setting_int_get(rv_extension_handle s, uint16_t key)
{
    (void)s, (void)key;
    return 0;
}

int rv_setting_int_set(rv_extension_handle s, uint16_t key, int32_t value)
{
    (void)s, (void)key, (void)value;
    return RV_OK;
}

void *FontFile_slots[3];
uint32_t FontCache_Instance[3];

void *UI_GetSelectionModel(void)
{
    return NULL;
}

int SelectionModel_GlyphsReady(void *model)
{
    return model == NULL;
}

/* The folder: each file's name and bytes. */
struct host_file {
    char name[160];
    uint8_t bytes[1024];
    uint32_t size;
};

struct rv_file {
    const struct host_file *of;
    uint32_t at;
};
static struct host_file folder[200];
static uint32_t in_folder;
static int files_open, allocations, lists, alloc_fails, write_fails, writes;
static uint8_t stored[256];
static uint32_t stored_bytes;
static void (*timed)(void *), (*ticking)(void *);
static int refreshed, fonts_drawn_again;

int rv_file_list(rv_extension_handle s, const char *path,
                 int (*each)(const char *name, int is_folder, void *arg), void *arg)
{
    (void)s;
    assert(!strcmp(path, "content:Fonts"));
    lists++;
    assert(each("Folder.ttf", 1, arg));
    for (uint32_t i = 0; i < in_folder; i++)
        assert(each(folder[i].name, 0, arg));
    return RV_OK;
}

int rv_file_open(rv_extension_handle s, const char *path, enum rv_file_mode mode,
                 struct rv_file **file)
{
    (void)s;
    assert(mode == RV_FILE_READ);
    if (!strncmp(path, "asset:", 6))
        return RV_NOT_FOUND;
    assert(!strncmp(path, "content:Fonts/", 14));
    for (uint32_t i = 0; i < in_folder; i++)
        if (!strcmp(folder[i].name, path + 14)) {
            *file = calloc(1, sizeof **file);
            (*file)->of = &folder[i];
            files_open++;
            return RV_OK;
        }
    return RV_NOT_FOUND;
}

int rv_file_size(rv_extension_handle s, struct rv_file *f, uint32_t *size)
{
    (void)s;
    *size = f->of->size;
    return RV_OK;
}

int rv_file_seek(rv_extension_handle s, struct rv_file *f, uint32_t at)
{
    (void)s;
    f->at = at;
    return RV_OK;
}

int rv_file_read(rv_extension_handle s, struct rv_file *f, void *out, uint32_t n,
                 uint32_t *got)
{
    (void)s;
    uint32_t left = f->at < f->of->size ? f->of->size - f->at : 0;
    *got = n < left ? n : left;
    memcpy(out, f->of->bytes + f->at, *got);
    f->at += *got;
    return RV_OK;
}

int folder_has_files(const char *path)
{
    assert(!strcmp(path, FONT_FOLDER));
    return in_folder != 0;
}

void rv_file_close(rv_extension_handle s, struct rv_file *f)
{
    (void)s;
    files_open--;
    free(f);
}

void *rv_alloc(rv_extension_handle s, uint32_t size)
{
    (void)s;
    if (alloc_fails)
        return NULL;
    allocations++;
    return malloc(size);
}

void rv_free(rv_extension_handle s, void *p)
{
    (void)s;
    allocations--;
    free(p);
}

uint32_t(rv_setting_read)(rv_extension_handle s, uint16_t key, void *out,
                          uint32_t capacity)
{
    (void)s;
    assert(key == KEY_FONT_FILES);
    uint32_t n = stored_bytes < capacity ? stored_bytes : capacity;
    memcpy(out, stored, n);
    return n;
}

int(rv_setting_write)(rv_extension_handle s, uint16_t key, uint8_t type,
                      const void *data, uint32_t bytes)
{
    (void)s;
    assert(key == KEY_FONT_FILES && type == RV_SETTING_TYPE_BLOB && bytes <= 255);
    if (write_fails)
        return RV_NOT_FOUND;
    writes++;
    memcpy(stored, data, bytes);
    stored_bytes = bytes;
    return RV_OK;
}

static struct rv_timer *test_timer_start(rv_extension_handle s, uint32_t ms, int repeat,
                                         void (*cb)(void *), void *arg)
{
    (void)s, (void)arg;
    void (**timer)(void *) = ms == LIST_KEPT_MS ? &timed : &ticking;
    assert((ms == LIST_KEPT_MS || ms == FOLDER_MS || ms == NEXT_FILE_MS) && !repeat &&
           !*timer);
    *timer = cb;
    return (struct rv_timer *)timer;
}

struct rv_timer *rv_timer_start(rv_extension_handle s, uint32_t ms,
                                void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 0, callback, arg);
}

struct rv_timer *rv_timer_repeat(rv_extension_handle s, uint32_t ms,
                                 void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 1, callback, arg);
}

static void test_timer_stop(rv_extension_handle s, struct rv_timer *timer)
{
    (void)s;
    assert(*(void (**)(void *))timer);
    *(void (**)(void *))timer = NULL;
}

void rv_timer_stop(rv_extension_handle s, struct rv_timer **timer)
{
    if (*timer)
        test_timer_stop(s, *timer);
    *timer = NULL;
}

void look_font(void)
{
    fonts_drawn_again++;
}

void rv_ui_refresh(rv_extension_handle s, const char *screen)
{
    (void)s;
    assert(!strcmp(screen, "font"));
    refreshed++;
}

uint32_t rv_log_write(rv_extension_handle s, uint32_t level, const char *format, ...)
{
    (void)s, (void)level, (void)format;
    return 0;
}

uint32_t rv_format(char *out, uint32_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out, capacity, format, args);
    va_end(args);
    return (uint32_t)n;
}

uint32_t rv_copy_utf8(char *out, uint32_t capacity, const char *text)
{
    uint32_t n = (uint32_t)strlen(text);
    if (n >= capacity)
        n = capacity - 1;
    while (n && text[n] && ((uint8_t)text[n] & 0xc0) == 0x80)
        n--;
    memcpy(out, text, n);
    out[n] = 0;
    return n;
}

static void fire(void (**timer)(void *))
{
    void (*cb)(void *) = *timer;
    assert(cb);
    *timer = NULL;
    cb(NULL);
}

static void w16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void w32(uint8_t *p, uint32_t v)
{
    w16(p, v >> 16);
    w16(p + 2, v & 0xffff);
}

/* A font file with the tables font_read looks at. */
static struct host_file *font(const char *name, const char *family, uint32_t weight,
                              int italic)
{
    static const uint32_t tags[] = {
        TAG('O', 'S', '/', '2'), TAG('c', 'm', 'a', 'p'), TAG('g', 'l', 'y', 'f'),
        TAG('h', 'e', 'a', 'd'), TAG('h', 'h', 'e', 'a'), TAG('h', 'm', 't', 'x'),
        TAG('l', 'o', 'c', 'a'), TAG('m', 'a', 'x', 'p'), TAG('n', 'a', 'm', 'e')};
    struct host_file *f = &folder[in_folder++];
    uint32_t at = 12 + 16 * RV_COUNT(tags), letters = (uint32_t)strlen(family);
    memset(f, 0, sizeof *f);
    strcpy(f->name, name);
    w32(f->bytes, 0x00010000);
    w16(f->bytes + 4, RV_COUNT(tags));
    for (uint32_t i = 0; i < RV_COUNT(tags); i++) {
        uint8_t *t = f->bytes + at, *record = f->bytes + 12 + 16 * i;
        uint32_t bytes = 36;
        if (tags[i] == TAG('O', 'S', '/', '2')) {
            bytes = 96;
            w16(t + 4, weight);
            w16(t + 6, 5);
            w16(t + 62, (uint32_t)italic);
        } else if (tags[i] == TAG('c', 'm', 'a', 'p')) {
            w16(t + 2, 1);
            w16(t + 4, 3);
            w16(t + 6, 1);
            w32(t + 8, 12);
            w16(t + 12, 4);
        } else if (tags[i] == TAG('h', 'e', 'a', 'd')) {
            bytes = 54;
            w32(t + 12, HEAD_MAGIC);
            w16(t + 18, 1000);
            w16(t + 44, (weight >= 700) | (uint32_t)italic << 1);
        } else if (tags[i] == TAG('m', 'a', 'x', 'p')) {
            w16(t + 4, 300);
        } else if (tags[i] == TAG('n', 'a', 'm', 'e')) {
            bytes = 18 + 2 * letters;
            w16(t + 2, 1);
            w16(t + 4, 18);
            w16(t + 6, 3);
            w16(t + 8, 1);
            w16(t + 10, 0x409);
            w16(t + 12, 1);
            w16(t + 14, 2 * letters);
            for (uint32_t c = 0; c < letters; c++)
                t[18 + 2 * c + 1] = (uint8_t)family[c];
        }
        w32(record, tags[i]);
        w32(record + 8, at);
        w32(record + 12, bytes);
        at += (bytes + 3) & ~3u;
        assert(at <= sizeof f->bytes);
    }
    f->size = at;
    return f;
}

/* The Font screen opens and has read the folder. */
static void open_screen(void)
{
    font_folder_opened(NULL);
    while (ticking)
        fire(&ticking);
    assert(!files_open);
}

/* The bytes of table `tag` in `f`. */
static uint8_t *table_of(struct host_file *f, uint32_t tag)
{
    struct table t = table_find(f->bytes, tag);
    assert(t.bytes);
    return f->bytes + t.offset;
}

static void fresh(void)
{
    font_folder_drop();
    assert(!allocations && !files_open && !timed && !ticking);
    in_folder = stored_bytes = 0;
    lists = writes = 0;
    font_own_load();
}

static int drawable(uint32_t value)
{
    int usable;
    return family_of(value, &usable) && usable;
}

static int row(uint32_t value, const char *name)
{
    return fonts_available(NULL, value) && !strcmp(fonts_label(NULL, value), name);
}

/* A family is one row, with its upright files nearest to 400 and 700. */
static void family_contracts(void)
{
    fresh();
    font("z-thin.ttf", "Zeta", 100, 0);
    font("z-regular.ttf", "Zeta", 400, 0);
    font("z-italic.ttf", "zeta", 400, 1);
    font("z-black.ttf", "Zeta", 900, 0);
    font("z-bold.OTF", "Zeta", 700, 0);
    font("z-bolditalic.ttf", "Zeta", 700, 1);
    font("alone.ttf", "Alpha", 400, 0);
    font("medium.ttf", "Medium", 400, 0);
    font("medium5.ttf", "Medium", 500, 0);
    font("._z-bold.ttf", "Hidden", 400, 0);
    font("notes.txt", "Notes", 400, 0);
    assert(!fonts_available(NULL, FONT_OWN) && !fonts_available(NULL, FONT_FOUND) &&
           !lists);
    open_screen();
    assert(row(FONT_FOUND, "Alpha") && row(FONT_FOUND + 1, "Medium") &&
           row(FONT_FOUND + 2, "Zeta") && !fonts_available(NULL, FONT_FOUND + 3));
    assert(lists == 1 && !files_open);
    char source[FONT_SOURCE_BYTES];
    source_of(found(0), source);
    assert(!strcmp(source, "/alone.ttf/"));
    source_of(found(1), source);
    assert(!strcmp(source, "/medium.ttf/"));
    source_of(found(2), source);
    assert(!strcmp(source, "/z-regular.ttf/z-bold.OTF"));
}

/* A font the iPod cannot use is listed by its file name, after the others. */
static void refused(const char *name, struct host_file *f)
{
    strcpy(f->name, name);
    font_folder_drop();
    open_screen();
    assert(row(FONT_FOUND, "Good") && drawable(FONT_FOUND));
    assert(row(FONT_FOUND + 1, name) && !drawable(FONT_FOUND + 1));
    assert(!own_choose(FONT_FOUND + 1 - FONT_FOUND) && !writes);
    in_folder--;
}

static void refusal_contracts(void)
{
    struct host_file *f;
    fresh();
    font("good.ttf", "Good", 400, 0);
    f = font("a", "A", 400, 0);
    w32(f->bytes, TAG('t', 't', 'c', 'f'));
    refused("collection.ttc", f);
    f = font("a", "A", 400, 0);
    w32(f->bytes, TAG('w', 'O', 'F', '2'));
    refused("web.woff2", f);
    f = font("a", "A", 400, 0);
    f->size -= 40;
    refused("short.ttf", f);
    f = font("a", "A", 400, 0);
    f->size = 0;
    refused("empty.ttf", f);
    f = font("a", "A", 400, 0);
    w32(f->bytes + 12 + 12, RVT_FONT_MAX + 1);
    refused("large.ttf", f);
    f = font("a", "A", 400, 0);
    w16(table_of(f, TAG('m', 'a', 'x', 'p')) + 4, GLYPHS_MAX + 1);
    refused("glyphs.ttf", f);
    f = font("a", "A", 400, 0);
    w32(table_of(f, TAG('h', 'e', 'a', 'd')) + 12, 0);
    refused("head.ttf", f);
    f = font("a", "A", 400, 0);
    w16(table_of(f, TAG('c', 'm', 'a', 'p')) + 6, 0);
    refused("symbol.ttf", f);
    f = font("a", "A", 400, 0);
    w32(f->bytes + 12 + 16 * 2, TAG('E', 'B', 'D', 'T'));
    refused("bitmaps.ttf", f);
    f = font("a", "", 400, 0);
    refused("nameless.ttf", f);
    /* A file name longer than the setting takes. */
    char longer[130];
    memset(longer, 'n', sizeof longer);
    strcpy(longer + 120, ".ttf");
    font(longer, "Longer", 400, 0);
    font_folder_drop();
    open_screen();
    assert(fonts_available(NULL, FONT_FOUND + 1) && !drawable(FONT_FOUND + 1));
}

/* The chosen font is FONT_OWN; the others move up, and as many rows stay. */
static void choice_contracts(void)
{
    fresh();
    font("a.ttf", "Alpha", 400, 0);
    font("b.ttf", "Beta", 400, 0);
    font("b-bold.ttf", "Beta", 700, 0);
    font("c.ttf", "Gamma", 400, 0);
    open_screen();
    assert(fonts_available(NULL, FONT_FOUND + 2) &&
           own_choose(FONT_FOUND + 1 - FONT_FOUND));
    assert(!strcmp(own_source, "/b.ttf/b-bold.ttf") && row(FONT_OWN, "Beta"));
    assert(row(FONT_FOUND, "Alpha") && row(FONT_FOUND + 1, "Gamma") &&
           !fonts_available(NULL, FONT_FOUND + 2));
    /* A restart reads the setting alone. */
    font_folder_drop();
    memset(own_name, 0, sizeof own_name);
    memset(own_source, 0, sizeof own_source);
    lists = 0;
    font_own_load();
    assert(row(FONT_OWN, "Beta") && !strcmp(own_source, "/b.ttf/b-bold.ttf") && !lists);
    /* The bold file went: it returns with its file. */
    folder[2].name[0] = '.';
    open_screen();
    assert(row(FONT_FOUND + 1, "Gamma") && !fonts_drawn_again &&
           !strcmp(own_source, "/b.ttf/b-bold.ttf"));
    /* Another one came: it is chosen with the font and draws. */
    strcpy(folder[2].name, "b-new.ttf");
    font_folder_drop();
    open_screen();
    assert(fonts_drawn_again == 1 && !strcmp(own_source, "/b.ttf/b-new.ttf"));
    /* The font went: it stays chosen, and the others are all listed. */
    font_folder_drop();
    folder[1].name[0] = '.';
    folder[2].name[0] = '.';
    open_screen();
    assert(row(FONT_OWN, "Beta") && row(FONT_FOUND + 1, "Gamma"));
    /* A setting that is not written leaves the font before. */
    write_fails = 1;
    assert(!own_choose(FONT_FOUND - FONT_FOUND) && row(FONT_OWN, "Beta") &&
           !strcmp(own_source, "/b.ttf/b-new.ttf"));
    write_fails = 0;
    own_forget();
    assert(!fonts_available(NULL, FONT_OWN) && !stored_bytes);
    /* A setting cut short is none. */
    stored_bytes = 3;
    memcpy(stored, "Bet", 3);
    font_own_load();
    assert(!fonts_available(NULL, FONT_OWN));
}

/* font_folder_font gives a family without its bold file the regular one. */
static void source_contracts(void)
{
    uint8_t buffer[RVT_HEADER_MAX_BYTES];
    struct rv_file *file;
    struct section place;
    fresh();
    struct host_file *regular = font("r.ttf", "R", 400, 0),
                     *bold = font("b.ttf", "R", 700, 0);
    assert(font_folder_font("/r.ttf/b.ttf", FONT_BOLD, buffer, &file, &place));
    assert(file->of == bold && !place.offset && place.bytes <= bold->size);
    rv_file_close(self, file);
    assert(font_folder_font("/r.ttf/b.ttf", FONT_REGULAR, buffer, &file, &place));
    assert(file->of == regular);
    rv_file_close(self, file);
    static const char *const without[] = {"/r.ttf/", "/r.ttf/gone.ttf",
                                          "/r.ttf/empty.ttf", "/r.ttf/short.ttf"};
    font("empty.ttf", "R", 700, 0)->size = 0;
    font("short.ttf", "R", 700, 0)->size -= 40;
    for (uint32_t i = 0; i < RV_COUNT(without); i++) {
        assert(font_folder_font(without[i], FONT_BOLD, buffer, &file, &place));
        assert(file->of == regular);
        rv_file_close(self, file);
    }
    assert(!font_folder_font("/gone.ttf/", FONT_REGULAR, buffer, &file, &place));
    assert(!font_folder_font("/short.ttf/", FONT_REGULAR, buffer, &file, &place));
    assert(!font_folder_font("/empty.ttf/", FONT_BOLD, buffer, &file, &place) &&
           !files_open);
}

/* The list goes once the closed screen no longer reads it. */
static void list_contracts(void)
{
    char name[16];
    fresh();
    for (int i = 0; i < 150; i++) {
        snprintf(name, sizeof name, "%03d.ttf", i);
        font(name, name, 400, 0);
    }
    /* One file at a time: no row before the last, then all at once. */
    refreshed = 0;
    font_folder_opened(NULL);
    for (int i = 0; i < FILES; i++) {
        assert(ticking && !refreshed && !fonts_available(NULL, FONT_FOUND));
        fire(&ticking);
    }
    assert(!ticking && refreshed == 1 && allocations == 1);
    assert(fonts_borrowed);
    assert(fonts_available(NULL, FONT_FOUND + FONTS_LISTED - 1));
    font_folder_released(NULL);
    font_folder_opened(NULL);
    assert(!timed && !ticking && fonts_available(NULL, FONT_FOUND));
    /* A theme brings another chosen font: an open screen reads the folder again,
     * a closed one drops its list. */
    font_folder_restart();
    assert(ticking && !fonts_available(NULL, FONT_FOUND));
    while (ticking)
        fire(&ticking);
    assert(fonts_available(NULL, FONT_FOUND));
    font_folder_released(NULL);
    font_folder_restart();
    assert(!allocations && !timed && !ticking && !fonts_borrowed);
    font_folder_opened(NULL);
    while (ticking)
        fire(&ticking);
    font_folder_released(NULL);
    fire(&timed);
    assert(!allocations && !timed && !fonts_available(NULL, FONT_FOUND));
    /* The screen closes before all are read. */
    font_folder_opened(NULL);
    fire(&ticking);
    fire(&ticking);
    font_folder_released(NULL);
    fire(&timed);
    assert(!allocations && !ticking);
    /* Without memory there is no list. */
    alloc_fails = 1;
    open_screen();
    assert(!fonts_available(NULL, FONT_FOUND) && !file_count);
    alloc_fails = 0;
    fresh();
    /* Nor without the module. An empty folder needs none. */
    font("a.ttf", "Alpha", 400, 0);
    folder_fails = 1;
    refreshed = 0;
    open_screen();
    assert(!fonts_available(NULL, FONT_FOUND) && !refreshed);
    folder_fails = 0;
    fresh();
    open_screen();
    assert(!fonts_available(NULL, FONT_FOUND) && !folder_loaded && fonts_borrowed);
}

int main(void)
{
    family_contracts();
    refusal_contracts();
    choice_contracts();
    source_contracts();
    list_contracts();
    fresh();
    puts("font folder contracts passed");
}
