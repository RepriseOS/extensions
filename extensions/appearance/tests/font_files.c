/* SPDX-License-Identifier: GPL-3.0-only */

/* fonts.c and font_setting.c against a FreeType of two faces: which characters a theme's font
 * takes from Helvetica and under which glyph index, that a font that fails to
 * open leaves nothing open and lets Helvetica draw, and that the Helvetica
 * faces close once no glyph is built. */

#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "firmware_crc.h"
#include "../font_place.c"
/* The host's theme_font is below. */
#define theme_font real_theme_font
#include "../font_source.c"
#undef theme_font
int theme_font(const char *id, uint32_t font, struct rv_file **file,
               struct section *place);
#include "../fonts.c"
#include "../font_setting.c"

rv_extension_handle self;
const struct main_service *main_module;

/* A face: its fields, and whether it has a character. */
struct host_face {
    uint8_t fields[256];
    int (*has)(uint32_t character);
    void *stream; /* a theme font's */
};

static int faces, files_open, allocations, sizes_made;
static int fail_stock, fail_theme, stream_kept, alloc_fails;
static uint32_t theme_crc = 0x1234, font_bytes = 1000;
static int theme_has_font = 1, passed_on, glyphs_ready = 1;
static int32_t font_setting = FONT_THEME;
static uint8_t slot[256];
static uint32_t slot_glyph;

static int in_helvetica(uint32_t c)
{
    return (c >= 0x20 && c < 0x180) || (c >= 0x391 && c <= 0x3c9) ||
           (c >= 0x400 && c < 0x460) || c == 0x20ac || c == 0xfb01 || c == 0x1f600;
}

/* Basic Latin and one letter of each other page, the first and the last. */
static int in_theme(uint32_t c)
{
    return (c >= 0x20 && c < 0x7f) || c == 0x391 || c == 0x45f;
}

static struct host_face *face_new(int (*has)(uint32_t), uint16_t units, uint32_t glyphs)
{
    struct host_face *f = calloc(1, sizeof *f);
    f->has = has;
    RV_FIELD(f->fields, FT_Face_units_per_EM, uint16_t) = units;
    RV_FIELD(f->fields, FT_Face_ascender, int16_t) = 1577;
    RV_FIELD(f->fields, FT_Face_num_glyphs, uint32_t) = glyphs;
    RV_FIELD(f->fields, FT_Face_glyph, void *) = slot;
    faces++;
    return f;
}

unsigned FT_Get_Char_Index(void *face, unsigned long c)
{
    struct host_face *f = face;
    return f->has((uint32_t)c) ? (unsigned)c + 1 : 0;
}

unsigned long FT_Get_Next_Char(void *face, unsigned long c, unsigned *index)
{
    struct host_face *f = face;
    assert(!index);
    while (++c < 0x20000)
        if (f->has((uint32_t)c))
            return c;
    return 0;
}

int FT_New_Face(void *library, const char *path, long index, void **face)
{
    (void)library, (void)index;
    assert(fonts_file(path) >= 0);
    if (fail_stock)
        return 1;
    *face = face_new(in_helvetica, 2048, 2000);
    return 0;
}

int FT_Open_Face(void *library, const void *args, long index, void **face)
{
    (void)library, (void)index;
    void *stream = RV_FIELD(args, FT_Open_Args_stream, void *);
    if (fail_theme) {
        if (!stream_kept)
            stream_close(stream);
        return 1;
    }
    struct host_face *f = face_new(in_theme, 1000, 300);
    f->stream = stream;
    *face = f;
    return 0;
}

int FT_Done_Face(void *face)
{
    struct host_face *f = face;
    if (f->stream)
        stream_close(f->stream);
    free(f);
    faces--;
    return 0;
}

int FT_New_Size(void *face, void **size)
{
    (void)face;
    *size = &sizes_made;
    sizes_made++;
    return 0;
}

int FT_Done_Size(void *size)
{
    (void)size;
    return 0;
}

int FT_Activate_Size(void *size)
{
    (void)size;
    return 0;
}

int FT_Set_Char_Size(void *face, long width, long height, unsigned hres, unsigned vres)
{
    (void)face, (void)width, (void)height, (void)hres, (void)vres;
    return 0;
}

int FT_Load_Glyph(void *face, unsigned glyph, int flags)
{
    (void)face, (void)flags;
    slot_glyph = glyph;
    return 0;
}

int FT_Render_Glyph(void *s, int mode)
{
    (void)s, (void)mode;
    return 0;
}

int ScalableFont_GetGlyphMetrics(void *font, uint32_t index, void *metrics)
{
    (void)font, (void)index, (void)metrics;
    return 0;
}

/* The firmware's side. */
void *FontFile_slots[3];
void *FontScaler_Engine = &faces;
uint32_t FontCache_Instance[3];

void *UI_GetSelectionModel(void)
{
    return &glyphs_ready;
}

int SelectionModel_GlyphsReady(void *model)
{
    return *(const int *)model;
}

/* The core. */
void *rv_alloc(rv_extension_handle s, uint32_t size)
{
    (void)s;
    if (alloc_fails && !--alloc_fails)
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

int rv_hook_bind(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s, (void)hook;
    return RV_OK;
}

int rv_hook_unbind(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s, (void)hook;
    return RV_OK;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    (void)next, (void)a, (void)b, (void)c, (void)d, (void)e, (void)f;
    passed_on++;
    return 0;
}

static void (*posted)(void *), (*timed)(void *);

int rv_ui_post(rv_extension_handle s, void (*cb)(void *), void *arg)
{
    (void)s, (void)arg;
    assert(!posted);
    posted = cb;
    return RV_OK;
}

static struct rv_timer *test_timer_start(rv_extension_handle s, uint32_t ms, int repeat,
                                         void (*cb)(void *), void *arg)
{
    (void)s, (void)arg;
    assert(ms == FALLBACK_IDLE_MS && !repeat && !timed);
    timed = cb;
    return (struct rv_timer *)&timed;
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

static void run(void (**callback)(void *))
{
    void (*cb)(void *) = *callback;
    assert(cb);
    *callback = NULL;
    cb(NULL);
}

int rv_file_seek(rv_extension_handle s, struct rv_file *f, uint32_t at)
{
    (void)s, (void)f, (void)at;
    return RV_OK;
}

static int disk_reads; /* without those of a hold */

/* What the read of a hold brings. */
static struct {
    int runs, result;
    uint32_t got;
} held_read;

int rv_file_read(rv_extension_handle s, struct rv_file *f, void *out, uint32_t n,
                 uint32_t *got)
{
    (void)s, (void)f;
    if (held_read.runs) {
        assert(held_read.got <= n);
        memset(out, 0x5a, held_read.got);
        *got = held_read.got;
        return held_read.result;
    }
    disk_reads++;
    *got = n;
    return RV_OK;
}

/* The work a hold waits for. */
static struct {
    int (*work)(void *arg);
    void (*done)(void *arg, int result);
    void *arg;
} work_waiting;

int rv_file_async(rv_extension_handle s, enum rv_file_when when, int (*work)(void *arg),
                  void (*done)(void *arg, int result), void *arg)
{
    (void)s;
    assert(when == RV_FILE_WHEN_NOW && !work_waiting.done);
    work_waiting.work = work;
    work_waiting.done = done;
    work_waiting.arg = arg;
    return RV_OK;
}

void rv_file_async_cancel(rv_extension_handle s, const void *arg)
{
    (void)s;
    if (work_waiting.arg == arg)
        work_waiting.done = NULL;
}

static uint32_t heap_free = 8 * 1024 * 1024;

uint32_t(rv_heap_free_bytes)(void)
{
    return heap_free;
}

int rv_file_size(rv_extension_handle s, struct rv_file *f, uint32_t *size)
{
    (void)s, (void)f;
    *size = 0;
    return RV_OK;
}

void rv_file_close(rv_extension_handle s, struct rv_file *f)
{
    (void)s, (void)f;
    files_open--;
}

int32_t rv_setting_int_get(rv_extension_handle s, uint16_t key)
{
    (void)s, (void)key;
    return font_setting;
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

int rv_file_open(rv_extension_handle s, const char *path, enum rv_file_mode mode,
                 struct rv_file **file)
{
    (void)s, (void)path, (void)mode, (void)file;
    return RV_NOT_FOUND;
}

int rv_setting_int_set(rv_extension_handle s, uint16_t key, int32_t value)
{
    (void)s, (void)key;
    font_setting = value;
    fonts_chosen();
    return RV_OK;
}

/* The folder module: a font called Own and one that cannot be used. */
static int names_read;

static const char *folder_name(uint32_t at, int *usable)
{
    *usable = !at;
    return at ? at == 1 ? "broken.ttf" : NULL : "Own";
}

static int folder_choose(uint32_t at, char *name, char *source)
{
    if (at)
        return 0;
    strcpy(name, "Own");
    strcpy(source, "/own.ttf/");
    return 1;
}

static int folder_find(const char *own, char *source)
{
    (void)own, (void)source;
    return 0;
}

static int folder_theme_name(const char *id, char *out, const char **family)
{
    assert(!strcmp(id, "test"));
    names_read++;
    *family = NULL;
    strcpy(out, "Lobster");
    return 1;
}

/* Which of the two modules are there. */
static int fonts_loaded, folder_loaded, fonts_fails, folder_fails;

const void *part(unsigned module, int wanted)
{
    static const struct fonts_service fonts = {
        fonts_module_use,     fonts_module_drawn, fonts_module_streamed,
        fonts_module_missing, fonts_module_hold,  fonts_module_release};
    static const struct folder_service folder = {.name = folder_name,
                                                 .choose = folder_choose,
                                                 .find = folder_find,
                                                 .theme_font_name = folder_theme_name};
    if (module == FONTS_MODULE)
        return (fonts_loaded |= wanted && !fonts_fails) ? &fonts : NULL;
    assert(module == FOLDER_MODULE);
    return (folder_loaded |= wanted && !folder_fails) ? &folder : NULL;
}

const void *part_borrow(unsigned module)
{
    (void)module;
    return NULL;
}

void part_return(unsigned module)
{
    (void)module;
}

void rv_module_unload(rv_extension_handle s, uint32_t module)
{
    (void)s;
    assert(module == FOLDER_MODULE && folder_loaded);
    folder_loaded = 0;
}

static int themed_fails;

const struct themed_service *themed_load(void)
{
    static const struct themed_service themed;
    return themed_fails ? NULL : &themed;
}

int folder_has_files(const char *folder)
{
    (void)folder;
    return 1;
}

void rv_ui_refresh(rv_extension_handle s, const char *screen)
{
    (void)s, (void)screen;
}

void rv_timer_stop(rv_extension_handle s, struct rv_timer **timer)
{
    (void)s;
    *timer = NULL;
}

void look_font(void)
{
}

uint32_t rv_copy_utf8(char *out, uint32_t capacity, const char *text)
{
    return (uint32_t)snprintf(out, capacity, "%s", text);
}

/* KEY_FONT_FILES. */
static uint8_t stored[256];
static uint32_t stored_bytes;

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
    memcpy(stored, data, bytes);
    stored_bytes = bytes;
    return RV_OK;
}

static struct look active = {.id = "test", .fonts = 3, .header_crc = 1};

const struct look *look_active(void)
{
    return &active;
}

const char *look_problem(enum look_pane pane)
{
    (void)pane;
    return NULL;
}

int theme_font(const char *id, uint32_t font, struct rv_file **file,
               struct section *place)
{
    assert((!strcmp(id, "test") || !theme_has_font) && font < FONT_COUNT);
    if (!theme_has_font)
        return 0;
    files_open++;
    *file = (struct rv_file *)&files_open;
    *place = (struct section){.offset = 4096, .bytes = font_bytes, .crc = theme_crc};
    return 1;
}

/* A font file opened as Apple opens it; 0 when Helvetica is to open. */
static int open_file(int font, void **face)
{
    *face = NULL;
    int theme = theme_face_open(FontScaler_Engine,
                                font ? "HelveticaBold.ttf" : "Helvetica.ttf", face);
    assert(theme == !!*face); /* Apple frees a face that is not NULL */
    return theme;
}

static void nothing_open(void)
{
    assert(!faces && !files_open && !allocations && !lacking[0] && !theme_face[0]);
}

/* Every character Helvetica has and the theme lacks has a rank, in order and
 * without gaps, that leads back to it. */
static void rank_contracts(void)
{
    void *face;
    int rank = 0;
    fonts_use("test");
    assert(open_file(FONT_REGULAR, &face) && faces == 1 && files_open == 1);
    assert(RV_FIELD(face, FT_Face_ascender, int16_t) == 1577 * 1000 / 2048);
    const struct lacking *l = lacking[FONT_REGULAR];
    assert(l->pages == 6);
    for (uint32_t c = 0; c < 0x20000; c++) {
        if (c < 0x10000 && in_helvetica(c) && !in_theme(c)) {
            assert(lacking_rank(l, c) == rank &&
                   lacking_character(l, (uint32_t)rank) == c);
            rank++;
        } else {
            assert(lacking_rank(l, c) == -1);
        }
    }
    assert(rank && !lacking_character(l, (uint32_t)rank));
    FT_Done_Face(face);
    nothing_open();
}

/* The faces open for a glyph, stay while more come and close after; the next
 * glyph opens them again, and they go with the theme's. */
static void idle_contracts(void)
{
    static uint8_t font[512];
    void *face;
    assert(open_file(FONT_REGULAR, &face) && faces == 1);
    FontFile_slots[0] = slot;
    FontCache_Instance[2] = 0;
    int euro = lacking_rank(lacking[0], 0x20ac);
    assert(render(font, FONT_REGULAR, (uint32_t)euro) == slot &&
           slot_glyph == 0x20ac + 1 && faces == 2);
    run(&posted);
    slot_glyph = 0;
    assert(render(font, FONT_REGULAR, (uint32_t)euro) == slot && !slot_glyph &&
           !posted);
    run(&timed);
    assert(faces == 2);
    run(&timed);
    assert(faces == 1 && !sizes && !timed && !posted);
    assert(render(font, FONT_REGULAR, 0) == slot && slot_glyph == 0x7f + 1 &&
           faces == 2);
    run(&posted);
    FT_Done_Face(face);
    nothing_open();
    run(&timed);
    assert(!timed && !closing);
    fail_stock = 1;
    assert(!render(font, FONT_REGULAR, 0) && !posted);
    fail_stock = 0;
    /* A face without memory for the glyph's size closes too. */
    assert(open_file(FONT_REGULAR, &face));
    alloc_fails = 1;
    assert(!render(font, FONT_REGULAR, 0) && faces == 2);
    run(&posted);
    run(&timed);
    assert(faces == 1 && !timed);
    FT_Done_Face(face);
    nothing_open();
}

/* A size's pixels for `value` units, up to whole ones, as FreeType has them. */
static int32_t size_pixels(int32_t value, int32_t scale)
{
    return (int32_t)((((int64_t)value * scale + 0x8000) >> 16) + 63) >> 6;
}

/* Each size Apple draws text at has Helvetica's ascent and descent whatever
 * the font's units per em are. The scales are those of Helvetica's faces. */
static void metric_contracts(void)
{
    static const int32_t scales[] = {24992, 26880, 33312, 35648, 37088, 43552,
                                     44928, 52384, 60288, 93600, 98752};
    static const int32_t units[] = {1000, 1024, 1200, 1500, 2000, 2048, 2500, 4096};
    for (uint32_t u = 0; u < RV_COUNT(units); u++)
        for (uint32_t s = 0; s < RV_COUNT(scales); s++) {
            int32_t scale =
                (int32_t)(((int64_t)scales[s] * 2048 + units[u] / 2) / units[u]);
            assert(size_pixels(line_metric(1577, 2048, units[u]), scale) ==
                   size_pixels(1577, scales[s]));
            assert(size_pixels(-line_metric(-471, 2048, units[u]), scale) ==
                   size_pixels(471, scales[s]));
        }
}

static int captioned(uint32_t value, const char *text)
{
    return !strcmp(fonts_caption(NULL, value), text);
}

/* Each way an open can fail leaves no face, file or memory, and the Font
 * setting says so under Theme. */
static void failed_open(void)
{
    void *face;
    fonts_use("test");
    assert(captioned(FONT_THEME, "Lobster") && !open_file(FONT_REGULAR, &face));
    nothing_open();
    assert(captioned(FONT_THEME, "Could not load font") &&
           captioned(FONT_HELVETICA, "Apple's Font") &&
           captioned(FONT_FIRST_BUNDLED, "Bundled Font"));
    /* Another choice says so once its own font failed. */
    font_setting = FONT_FIRST_BUNDLED;
    assert(captioned(FONT_THEME, "Lobster") &&
           captioned(FONT_FIRST_BUNDLED, "Bundled Font"));
    fonts_use("@inter");
    missing_font = 1;
    assert(captioned(FONT_FIRST_BUNDLED, "Could not load font"));
    font_setting = FONT_THEME;
    fonts_use("test");
    missing_font = 1;
    assert(fonts_drawn("test"));
}

/* The setting rests on FONT_OWN for a font of the folder, and on the font
 * before for one that cannot be used. */
static void folder_contracts(void)
{
    folder_loaded = 1; /* the Font screen is open */
    font_setting = FONT_HELVETICA;
    fonts_chosen();
    assert(!strcmp(source("test"), "") && !fonts_available(NULL, FONT_OWN));
    rv_setting_int_set(self, KEY_FONT, FONT_FOUND + 1);
    assert(font_setting == FONT_HELVETICA && !own_source[0]);
    rv_setting_int_set(self, KEY_FONT, FONT_FOUND);
    assert(font_setting == FONT_OWN && !strcmp(source("test"), "/own.ttf/"));
    rv_setting_int_set(self, KEY_FONT, FONT_FOUND + 1);
    assert(font_setting == FONT_OWN && own_source[0]);
    assert(!fonts_label(NULL, FONT_HELVETICA) &&
           !strcmp(fonts_label(NULL, FONT_OWN), "Own"));
    assert(captioned(FONT_OWN, "Fonts Folder") &&
           captioned(FONT_FOUND + 1, "Can't Use This Font"));
    fonts_boot();
    assert(fonts_drawn("/own.ttf/"));
    missing_font = 1;
    assert(captioned(FONT_OWN, "Font unavailable"));
    /* The setting without its files is Theme. */
    stored_bytes = 0;
    font_own_load();
    fonts_chosen();
    assert(font_setting == FONT_THEME);
    rv_setting_int_set(self, KEY_FONT, FONT_FOUND);
    rv_setting_int_set(self, KEY_FONT, FONT_THEME);
    assert(font_setting == FONT_THEME && !own_source[0] &&
           !strcmp(source("test"), "test"));
    fonts_use("test");
}

static void failure_contracts(void)
{
    void *face;
    theme_has_font = 0;
    failed_open();
    /* The look on the screen has no font: that is no failure. */
    active.fonts = 0;
    assert(captioned(FONT_THEME, "Helvetica"));
    active.fonts = 3;
    theme_has_font = 1;
    fail_theme = 1;
    for (stream_kept = 0; stream_kept < 2; stream_kept++)
        failed_open();
    fail_theme = 0;
    fail_stock = 1;
    failed_open();
    fail_stock = 0;
    for (int at = 1; at <= 2; at++) {
        alloc_fails = at;
        failed_open();
    }
    alloc_fails = 0;
    /* A bold font that is missing says nothing: the theme can lack it. */
    fonts_use("test");
    theme_has_font = 0;
    assert(!open_file(FONT_BOLD, &face) && captioned(FONT_THEME, "Lobster"));
    /* The folder's fonts have their regular one there: neither opened. */
    folder_loaded = 1;
    rv_setting_int_set(self, KEY_FONT, FONT_FOUND);
    folder_loaded = 0;
    assert(font_setting == FONT_OWN &&
           stored_bytes == sizeof "Own" + sizeof "/own.ttf/");
    fonts_boot();
    assert(!open_file(FONT_BOLD, &face) && captioned(FONT_OWN, "Font unavailable"));
    rv_setting_int_set(self, KEY_FONT, FONT_THEME);
    assert(!stored_bytes);
    fonts_use("test");
    theme_has_font = 1;
}

/* After disk mode a file opens on the font it had: the same one again, and
 * Helvetica for another, which asks for the fonts to reopen. */
static void reopen_contracts(void)
{
    void *face;
    fonts_use("test");
    for (int i = 0; i < 2; i++) {
        assert(open_file(FONT_REGULAR, &face) && fonts_drawn("test"));
        FT_Done_Face(face);
    }
    theme_crc++;
    assert(!open_file(FONT_REGULAR, &face) && !fonts_drawn("test"));
    nothing_open();
    fonts_use("test");
    assert(open_file(FONT_REGULAR, &face) && fonts_drawn("test"));
    FT_Done_Face(face);
    /* Helvetica stands in after the theme's font, then the other way round. */
    theme_has_font = 0;
    assert(!open_file(FONT_REGULAR, &face) && !fonts_drawn("test"));
    fonts_use("test");
    assert(!open_file(FONT_REGULAR, &face) && fonts_drawn("test"));
    theme_has_font = 1;
    assert(!open_file(FONT_REGULAR, &face) && !fonts_drawn("test"));
    nothing_open();
    /* Other files, and every file while Helvetica draws, are Apple's. */
    assert(!theme_face_open(FontScaler_Engine, "Resources:Fonts:Hiragino.ttf", &face));
    fonts_use("");
    assert(!open_file(FONT_REGULAR, &face));
    nothing_open();
}

/* The fonts module loads for the first font other than Helvetica, and the folder
 * module for the name of a theme's font. Without memory Helvetica draws. */
static void module_contracts(void)
{
    assert(fonts_drawn("") && !fonts_drawn("test") && !fonts_streamed());
    /* A theme's font waits for the look. */
    fonts_boot();
    assert(!fonts_loaded && fonts_ready("") && !fonts_loaded);
    fonts_fails = 1;
    assert(!fonts_ready("test") && !fonts_loaded && !fonts_drawn("test"));
    fonts_use("test");
    assert(!source_id[0]);
    fonts_fails = 0;
    themed_fails = 1;
    assert(!fonts_ready("test") && !fonts_loaded);
    themed_fails = 0;
    folder_fails = 1;
    assert(captioned(FONT_THEME, "Theme's Font") && !names_read);
    folder_fails = 0;
    assert(captioned(FONT_THEME, "Lobster") && names_read == 1 && !folder_loaded);
    assert(fonts_ready("test"));
    fonts_use("test");
    assert(fonts_loaded && fonts_drawn("test") && fonts_streamed() && !fonts_drawn(""));
    fonts_use("");
}

static int holds_done;

static void hold_ready(void)
{
    holds_done++;
}

static void work_delivers(int result, uint32_t got)
{
    void (*done)(void *arg, int result) = work_waiting.done;
    assert(done);
    held_read.runs = 1;
    held_read.result = result;
    held_read.got = got;
    result = work_waiting.work(work_waiting.arg);
    held_read.runs = 0;
    work_waiting.done = NULL;
    done(work_waiting.arg, result);
}

/* A held file answers FreeType's reads until it is let go. A failed read, a large file
 * and little free memory leave it on the disk. */
static void hold_contracts(void)
{
    void *face;
    uint8_t out[16];
    fonts_use("test");
    assert(fonts_module_hold("test", FONT_REGULAR, hold_ready) && files_open == 1 &&
           allocations == 1);
    work_delivers(RV_OK, 1000);
    assert(holds_done == 1 && !files_open && allocations == 1);
    assert(open_file(FONT_REGULAR, &face));
    void *stream = ((struct host_face *)face)->stream;
    disk_reads = 0;
    assert(stream_read(stream, 984, out, 16) == 16 && out[15] == 0x5a && !disk_reads);
    /* Past its end the file answers, as for the other font of the source. */
    stream_read(stream, 990, out, 16);
    assert(disk_reads == 1);
    theme_crc++;
    assert(fonts_module_hold("test", FONT_REGULAR, hold_ready));
    work_delivers(RV_OK, 1000);
    stream_read(stream, 0, out, 16);
    assert(disk_reads == 2);
    theme_crc--;
    fonts_module_release();
    stream_read(stream, 16, out, 16);
    assert(disk_reads == 3);
    FT_Done_Face(face);
    nothing_open();

    assert(fonts_module_hold("test", FONT_BOLD, hold_ready));
    work_delivers(RV_NOT_FOUND, 0);
    assert(holds_done == 3 && !held[FONT_BOLD].whole);
    nothing_open();
    assert(fonts_module_hold("test", FONT_BOLD, hold_ready));
    work_delivers(RV_OK, 999);
    nothing_open();
    /* Let go while the read runs. */
    assert(fonts_module_hold("test", FONT_BOLD, hold_ready));
    fonts_module_release();
    assert(!work_waiting.done);
    nothing_open();
    heap_free = HOLD_SPARE + 999;
    assert(!fonts_module_hold("test", FONT_BOLD, hold_ready));
    heap_free++;
    assert(fonts_module_hold("test", FONT_BOLD, hold_ready));
    fonts_module_release();
    assert(!work_waiting.done);
    font_bytes = HOLD_MAX + 1;
    heap_free = 8 * 1024 * 1024;
    assert(!fonts_module_hold("test", FONT_BOLD, hold_ready));
    font_bytes = 1000;
    alloc_fails = 1;
    assert(!fonts_module_hold("test", FONT_BOLD, hold_ready));
    alloc_fails = 0;
    theme_has_font = 0;
    assert(!fonts_module_hold("", FONT_BOLD, hold_ready));
    theme_has_font = 1;
    nothing_open();
}

int main(void)
{
    static const struct main_service host = {.fonts_settled = fonts_settled,
                                             .fonts_file = fonts_file,
                                             .font_bundled = font_bundled};
    main_module = &host;
    module_contracts();
    metric_contracts();
    rank_contracts();
    idle_contracts();
    failure_contracts();
    folder_contracts();
    reopen_contracts();
    hold_contracts();
    assert(names_read == 1);
    puts("PASS: characters from Helvetica, idle close, failed opens, disk mode");
    return 0;
}
