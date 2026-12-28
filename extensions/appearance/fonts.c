/* SPDX-License-Identifier: GPL-3.0-only */

/* Theme fonts. A theme file can hold a regular and a bold font, the
 * extension ships some as assets, which a theme file can name, and the
 * listener can copy others to /Reprise/Fonts/. They draw the text Apple draws
 * in Helvetica and Helvetica Bold. FontFile_Construct opens a font file with
 * FT_New_Face when its first font opens. For Helvetica.ttf and
 * HelveticaBold.ttf this hook opens the source's font with FT_Open_Face on a
 * stream over its section of the theme file, over the asset or over the file.
 * FreeType reads the stream while Apple builds glyphs, on the UI task or in
 * the glyph pass of a library load, and closes it with the face, before disk
 * mode unmounts the volumes. The theme and the Font setting decide at load; a
 * later change reopens the fonts in the switch module. Below, the theme's font
 * is the font of any source.
 *
 * A character the theme's font lacks draws in Helvetica. Its glyph index is
 * the theme font's glyph count plus the character's rank among all that are
 * missing: Apple's strikes have a table from their lowest index to their
 * highest, so the indices stay close together. The glyphs come from a
 * Helvetica face of the extension's own beside Apple's three font files, with
 * an FT_Size per font at that font's size, and land in the font's own strikes.
 * Text drawing asks for indices alone. The face opens for a glyph build and
 * closes FALLBACK_IDLE_MS after the last one, as each face holds about 50 KB of
 * tables. It closes with the theme's face too: an open font file keeps disk
 * mode from unmounting the firmware's volume. */

#include "fonts.h"
#include "ext.h"
#include "look.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "theme.h"
#include <stddef.h>

#define FONT_LABEL(id) RV_TEXT(font, id),
const rv_text_id font_labels[FONT_CHOICES] = {RV_TEXT(theme), RV_TEXT(font, helvetica),
                                              RVT_FONT_FAMILIES(FONT_LABEL)
                                                  /* fonts_label names these */
                                                  [FONT_OWN... FONT_CHOICES - 1] =
                                                      RV_TEXT(font, label)};

static const char *const files[FONT_COUNT] = {"Helvetica.ttf", "HelveticaBold.ttf"};
/* The source whose fonts draw; empty for Helvetica. */
static char source_id[FONT_SOURCE_BYTES];
/* Bit per font file: it has opened since fonts_use. crc is theme_font's
 * checksum of the font it opened on, 0 for Helvetica. A file that would open
 * on another font after disk mode opens on Helvetica: Apple's permanent
 * strikes hold the glyph indices of the first one. */
static uint32_t opened;
static uint32_t opened_crc[FONT_COUNT];
/* The Font setting before a change. */
static int chosen;
/* The source's font did not open: Helvetica draws in its place. */
static int missing_font;
/* Whether the hooks are bound. */
static int bound;
/* Scripts' glyph indices start here; fallback indices stay below. */
#define FALLBACK_LIMIT 0x6000
/* A font file opened on another font than its strikes came from: letters can
 * be wrong until the fonts reopen. */
static int refused;
/* The characters Helvetica has and the theme's font lacks, up to U+FFFF: a
 * bitmap for each 256 of them with one. */
struct lacking_page {
    uint16_t high, first; /* the characters' high byte; the rank of the first */
    uint32_t bits[8];
};
struct lacking {
    uint8_t page[256]; /* by high byte, the page's number from 1; 0 for none */
    uint32_t pages;
    struct lacking_page at[];
};

/* Per font file: the theme's face, its glyph count and what it lacks while
 * open, Apple's path of the Helvetica file, and the fallback face over it. */
static void *theme_face[FONT_COUNT];
static uint32_t theme_glyphs[FONT_COUNT];
static struct lacking *lacking[FONT_COUNT];
static char helvetica_path[FONT_COUNT][64];
static void *fallback[FONT_COUNT];
/* The fallback face's size for each font that has drawn from it. */
struct fallback_size {
    struct fallback_size *next;
    const void *font;
    void *size;
    int file;
};
static struct fallback_size *sizes;
/* The fallback glyph in its face's glyph slot, rendered at this size; NULL
 * for none. Apple asks for a glyph's metrics, then for its pixels. */
static const struct fallback_size *loaded_size;
static uint32_t loaded_rank;

/* The fallback faces close once no glyph came from them for this long. */
#define FALLBACK_IDLE_MS 2000
static int closing;       /* the check is posted or its timer runs */
static int fallback_used; /* since the last check */

/* The stream of the last FT_Open_Face call has closed. */
static int stream_closed;

/* An FT_StreamRec over `bytes` of a theme file or an asset from `base`. */
struct font_stream {
    uint8_t record[FT_Stream_bytes];
    struct rv_file *file;
    uint32_t base;
    uint32_t at; /* the file's position from `base` */
    int font;
};

/* Bound while a source's fonts draw. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_FontFile_Construct_FT_New_Face_call, fonts_open_face),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphIndex_slot, fonts_glyph_index),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphMetrics_slot, fonts_glyph_metrics),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_RenderGlyph_slot, fonts_glyph_render),
};

/* The fallback face of font file `file` closes, its sizes with it. */
static void fallback_close(int file)
{
    loaded_size = NULL;
    if (fallback[file])
        FT_Done_Face(fallback[file]);
    fallback[file] = NULL;
    for (struct fallback_size **at = &sizes; *at;) {
        struct fallback_size *s = *at;
        if (s->file == file) {
            *at = s->next;
            rv_free(self, s);
        } else {
            at = &s->next;
        }
    }
}

static void idle_check(void *arg);

/* UI task. Without memory for the timer the faces stay open until the next
 * glyph asks again. */
static void idle_wait(void *arg)
{
    (void)arg;
    fallback_used = 0;
    if (!rv_timer_start(self, FALLBACK_IDLE_MS, 0, idle_check, NULL))
        closing = 0;
}

/* A library load can build glyphs off the UI task. fonts_settled is 0 until
 * that pass is done. */
static void idle_check(void *arg)
{
    if (!fallback[FONT_REGULAR] && !fallback[FONT_BOLD]) {
        closing = 0;
    } else if (fallback_used || !fonts_settled()) {
        idle_wait(arg);
    } else {
        closing = 0;
        for (int file = 0; file < FONT_COUNT; file++)
            fallback_close(file);
    }
}

/* A glyph came from a fallback face. Any task. */
static void fallback_touch(void)
{
    fallback_used = 1;
    if (!closing) {
        closing = 1;
        if (rv_ui_post(self, idle_wait, NULL) != RV_OK)
            closing = 0;
    }
}

void fonts_use(const char *id)
{
    uint32_t n = 0;
    while (n < sizeof source_id - 1 && id[n])
        n++;
    memset(source_id, 0, sizeof source_id);
    memcpy(source_id, id, n);
    opened = 0;
    refused = 0;
    missing_font = 0;
    if (bound == !!source_id[0])
        return;
    bound = !bound;
    for (uint32_t i = 0; i < sizeof hooks / sizeof *hooks; i++) {
        if (!bound)
            rv_hook_unbind(self, &hooks[i]);
        else if (rv_hook_bind(self, &hooks[i]) != RV_OK)
            rv_log_error(self, "font hook %u not bound", (unsigned)i);
    }
}

/* The source for the Font setting, `theme` while it is on Theme. */
static const char *source(const char *theme)
{
    uint32_t value = (uint32_t)rv_setting_get_int(self, KEY_FONT);
    if (value == FONT_THEME)
        return theme;
    if (value == FONT_OWN)
        return font_own_source();
    value -= FONT_FIRST_BUNDLED;
    return value < FONT_BUNDLED ? font_bundled[value] : "";
}

void fonts_chosen(void)
{
    int asked = rv_setting_get_int(self, KEY_FONT), value = asked;
    if (value > FONT_OWN)
        value = font_folder_choose((uint32_t)value) ? FONT_OWN : chosen;
    if (value == FONT_OWN && !font_own_source()[0])
        value = FONT_THEME;
    if (value != FONT_OWN)
        font_own_forget();
    chosen = value;
    if (value != asked)
        rv_setting_set_int(self, KEY_FONT, value);
}

const char *fonts_label(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return value < FONT_OWN ? NULL : font_folder_name(value);
}

int fonts_available(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return value < FONT_OWN || font_folder_has(value);
}

void fonts_boot(const char *id)
{
    fonts_use(source(id));
}

int fonts_drawn(const char *id)
{
    return !refused && !strcmp(id, source_id);
}

int fonts_streamed(void)
{
    return source_id[0] != 0;
}

const char *fonts_wanted(void)
{
    const struct look *active = look_active();
    return source(active->fonts & 1u << FONT_REGULAR ? active->id : "");
}

/* The font Theme draws: the one of the theme on the screen, or Helvetica. Its
 * file is read once for each theme. */
static const char *theme_draws(void)
{
    static char name[RVT_NAME_BYTES];
    static uint32_t crc; /* the header checksum of the theme `name` is from */
    const struct look *active = look_active();
    if (!(active->fonts & 1u << FONT_REGULAR))
        return rv_text(self, RV_TEXT(font, helvetica));
    if (crc != active->header_crc) {
        crc = active->header_crc;
        if (!theme_font_name(active->id, name))
            name[0] = 0;
    }
    return name[0] ? name : rv_text(self, RV_TEXT(font, of_theme));
}

/* The font asked for and what stands in its way. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    const char *problem = look_problem(PANE_FONT);
    if (problem)
        return problem;
    /* A choice that waits for its switch has opened no font yet. */
    if (missing_font && value == (uint32_t)rv_setting_get_int(self, KEY_FONT) &&
        !strcmp(source_id, fonts_wanted()))
        return rv_text(self, value == FONT_OWN ? RV_TEXT(problem, font_unavailable)
                                               : RV_TEXT(problem, load_font));
    if (value >= FONT_OWN)
        return rv_text(self, font_folder_usable(value) ? RV_TEXT(font, from_folder)
                                                       : RV_TEXT(font, unusable));
    if (value == FONT_THEME)
        return theme_draws();
    return rv_text(self, value == FONT_HELVETICA ? RV_TEXT(font, apple)
                                                 : RV_TEXT(font, bundled));
}

int fonts_settled(void)
{
    void *model = UI_GetSelectionModel();
    const void *fonts = (const void *)FontCache_Instance[2];
    int open = 0;
    if (!fonts || !RV_FIELD(fonts, Array_count, uint32_t))
        return 1;
    for (int slot = 0; slot < 3; slot++)
        open |= FontFile_slots[slot] != NULL;
    return open && (!model || SelectionModel_GlyphsReady(model));
}

/* FT_Stream read: with count 0 a seek, 0 when it worked; else the bytes read.
 * The file seeks only when a read starts somewhere else than the last ended. */
static unsigned long stream_read(void *stream, unsigned long offset, unsigned char *buffer,
                                 unsigned long count)
{
    struct font_stream *s = stream;
    uint32_t got = 0;
    if (!count)
        return offset > RV_FIELD(s->record, FT_Stream_size, uint32_t);
    if (offset != s->at && rv_file_seek(self, s->file, s->base + offset) != RV_OK) {
        s->at = 0xffffffffu;
        return 0;
    }
    if (rv_file_read(self, s->file, buffer, count, &got) != RV_OK)
        got = 0;
    s->at = got == count ? offset + got : 0xffffffffu;
    return got;
}

/* FT_Stream close, as the theme's face closes: the fallback face beside it
 * closes too, before disk mode unmounts the firmware's volume. FreeType leaves
 * an outside stream's record to its owner. */
static void stream_close(void *stream)
{
    struct font_stream *s = stream;
    fallback_close(s->font);
    theme_face[s->font] = NULL;
    if (lacking[s->font])
        rv_free(self, lacking[s->font]);
    lacking[s->font] = NULL;
    stream_closed = 1;
    rv_file_close(self, s->file);
    rv_free(self, s);
}

int fonts_file(const char *path)
{
    const char *name = path;
    for (const char *c = path; *c; c++)
        if (*c == ':' || *c == '/')
            name = c + 1;
    for (int f = 0; f < FONT_COUNT; f++)
        if (!strcmp(name, files[f]))
            return f;
    return -1;
}

/* What theme face `face` lacks of Helvetica's face `stock`; NULL without
 * memory. The first walk counts the pages, the second fills them. */
static struct lacking *lacking_find(void *stock, void *face)
{
    struct lacking *l = NULL;
    for (int fill = 0; fill < 2; fill++) {
        uint32_t pages = 0, rank = 0, high = 256;
        for (uint32_t c = FT_Get_Next_Char(stock, 0, NULL); c && c < 0x10000;
             c = FT_Get_Next_Char(stock, c, NULL)) {
            if (FT_Get_Char_Index(face, c))
                continue;
            if (c >> 8 != high) {
                if (pages == 255)
                    break;
                high = c >> 8;
                pages++;
                if (fill) {
                    l->page[high] = (uint8_t)pages;
                    l->at[pages - 1].high = (uint16_t)high;
                    l->at[pages - 1].first = (uint16_t)rank;
                }
            }
            if (fill)
                l->at[pages - 1].bits[(c & 255) >> 5] |= 1u << (c & 31);
            rank++;
        }
        if (fill)
            break;
        uint32_t bytes = sizeof *l + pages * sizeof l->at[0];
        if (!(l = rv_alloc(self, bytes)))
            return NULL;
        memset(l, 0, bytes);
        l->pages = pages;
    }
    return l;
}

/* The rank of `character` among those `l` holds, or -1. */
static int lacking_rank(const struct lacking *l, uint32_t character)
{
    uint32_t number = character < 0x10000 ? l->page[character >> 8] : 0;
    if (!number)
        return -1;
    const struct lacking_page *p = &l->at[number - 1];
    uint32_t word = (character & 255) >> 5, bit = 1u << (character & 31);
    int rank = p->first;
    if (!(p->bits[word] & bit))
        return -1;
    for (uint32_t w = 0; w <= word; w++)
        for (uint32_t bits = w < word ? p->bits[w] : p->bits[w] & (bit - 1); bits;
             bits &= bits - 1)
            rank++;
    return rank;
}

/* The character of rank `rank`; 0 past the last. */
static uint32_t lacking_character(const struct lacking *l, uint32_t rank)
{
    uint32_t n = l->pages;
    while (n && l->at[n - 1].first > rank)
        n--;
    if (!n)
        return 0;
    const struct lacking_page *p = &l->at[n - 1];
    rank -= p->first;
    for (uint32_t c = 0; c < 256; c++)
        if (p->bits[c >> 5] & 1u << (c & 31) && !rank--)
            return (uint32_t)p->high << 8 | c;
    return 0;
}

/* Helvetica's line metric `value` of `from` units per em in units of `to`,
 * rounded to the nearest and a half toward 0. FreeType rounds a size's descent
 * up to whole pixels, and at 6 points Helvetica's -471 is just past 3 of them:
 * cut to -229 of 1000 units it is 3, and centred titles draw a row lower. */
static int32_t line_metric(int32_t value, int32_t from, int32_t to)
{
    int32_t twice = 2 * (value < 0 ? -value : value) * to;
    int32_t rounded = (twice + from - 1) / (2 * from);
    return value < 0 ? -rounded : rounded;
}

/* Theme face `face` takes the line metrics of Apple's Helvetica `stock`,
 * scaled to its own units per em: FT_Set_Char_Size makes the size's ascent
 * and descent from them, ScalableFont_Init places every baseline by those,
 * and it takes the line gap as max_advance_height less height. The style flags
 * are Helvetica's too: Font_style comes from them, the Scripts extension
 * emboldens by it, and bold files cut from a variable font often lack the flag. */
static void helvetica_metrics(const void *stock, void *face)
{
    static const uint8_t fields[] = {FT_Face_ascender, FT_Face_descender, FT_Face_height,
                                     FT_Face_max_advance_height};
    RV_FIELD(face, FT_Face_style_flags, uint32_t) =
        RV_FIELD(stock, FT_Face_style_flags, uint32_t);
    int32_t from = RV_FIELD(stock, FT_Face_units_per_EM, uint16_t);
    int32_t to = RV_FIELD(face, FT_Face_units_per_EM, uint16_t);
    for (uint32_t i = 0; from && to && i < sizeof fields; i++)
        RV_FIELD(face, fields[i], int16_t) =
            (int16_t)line_metric(RV_FIELD(stock, fields[i], int16_t), from, to);
}

/* Theme face `face` of font file `font` set up from Apple's Helvetica: its
 * line metrics and the characters it lacks. 0 when Helvetica does not open or
 * memory runs out. */
static int face_prepare(void *library, int font, void *face)
{
    void *stock;
    if (FT_New_Face(library, helvetica_path[font], 0, &stock))
        return 0;
    helvetica_metrics(stock, face);
    lacking[font] = lacking_find(stock, face);
    FT_Done_Face(stock);
    return lacking[font] != NULL;
}

/* The theme's font `font` opened as `*face`; 0 when the theme lacks it,
 * FreeType refuses it, memory runs out, or the file opened on another font
 * before. `*crc` is the checksum of the theme's font, 0 when it lacks it. */
static int open_theme_font(void *library, int font, void **face, uint32_t *crc)
{
    struct font_stream *s = rv_alloc(self, sizeof *s);
    struct section place;
    if (!s)
        return 0;
    memset(s, 0, sizeof *s);
    if (!theme_font(source_id, (uint32_t)font, &s->file, &place)) {
        rv_free(self, s);
        return 0;
    }
    s->base = place.offset;
    s->at = 0xffffffffu;
    s->font = font;
    *crc = place.crc;
    if (opened & 1u << font && *crc != opened_crc[font]) {
        stream_close(s);
        return 0;
    }
    RV_FIELD(s->record, FT_Stream_size, uint32_t) = place.bytes;
    RV_FIELD(s->record, FT_Stream_read, void *) = (void *)stream_read;
    RV_FIELD(s->record, FT_Stream_close, void *) = (void *)stream_close;
    uint8_t args[FT_Open_Args_bytes];
    memset(args, 0, sizeof args);
    RV_FIELD(args, FT_Open_Args_flags, uint32_t) = FT_OpenFlag_Stream;
    RV_FIELD(args, FT_Open_Args_stream, void *) = s;
    stream_closed = 0;
    if (FT_Open_Face(library, args, 0, face)) {
        /* FreeType closes the stream of a failed open, except when it has no
         * memory to take the stream. */
        if (!stream_closed)
            stream_close(s);
        return 0;
    }
    if (face_prepare(library, font, *face))
        return 1;
    FT_Done_Face(*face);
    *face = NULL;
    return 0;
}

/* The font file at Apple's `path` opened on the theme's font as `*face`; 0
 * when Helvetica is to open there. */
static int theme_face_open(void *library, const char *path, void **face)
{
    int font = source_id[0] ? fonts_file(path) : -1;
    if (font < 0)
        return 0;
    uint32_t n = 0, crc = 0, bit = 1u << font;
    for (const char *c = path; *c && n < sizeof helvetica_path[0] - 1; c++)
        helvetica_path[font][n++] = *c;
    helvetica_path[font][n] = 0;
    int theme = open_theme_font(library, font, face, &crc);
    if (!(opened & bit))
        opened_crc[font] = theme ? crc : 0;
    else if (crc != opened_crc[font] || (crc && !theme))
        refused = 1;
    opened |= bit;
    if (!theme) {
        /* A theme can lack a bold font. Other sources have their regular one
         * there, so without a bold one they have none. */
        missing_font |=
            font == FONT_REGULAR || source_id[0] == '@' || source_id[0] == '/';
        return 0;
    }
    theme_face[font] = *face;
    theme_glyphs[font] = RV_FIELD(*face, FT_Face_num_glyphs, uint32_t);
    return 1;
}

/* FontFile_Construct_FT_New_Face_call: (library, path, face index, face). */
uint32_t fonts_open_face(uint32_t library, uint32_t path, uint32_t index, uint32_t face,
                         const void *next)
{
    if (!index && theme_face_open((void *)library, (const char *)path, (void **)face))
        return 0;
    return rv_hook_next(next, library, path, index, face, 0, 0);
}

/* The theme font file `font` draws from, by the face of its font file slot;
 * -1 for Apple's files, the CJK fonts among them, and for a closed font. */
static int theme_of(const void *font)
{
    int32_t slot = RV_FIELD(font, ScalableFont_file_slot, int32_t);
    void *file = slot >= 0 && slot < 3 ? FontFile_slots[slot] : NULL;
    void *face = file ? RV_FIELD(file, FontFile_face, void *) : NULL;
    for (int f = 0; face && f < FONT_COUNT; f++)
        if (face == theme_face[f])
            return f;
    return -1;
}

/* Helvetica for font file `file`, opened on first use. */
static void *helvetica(int file)
{
    if (!fallback[file] && helvetica_path[file][0] && FontScaler_Engine &&
        FT_New_Face(FontScaler_Engine, helvetica_path[file], 0, &fallback[file]))
        fallback[file] = NULL;
    return fallback[file];
}

/* The Helvetica glyph of the character of rank `rank`, loaded and rendered
 * in the fallback face's slot at the size of `font`; NULL when it fails. */
static void *render(const void *font, int file, uint32_t rank)
{
    uint32_t glyph;
    void *face = helvetica(file);
    struct fallback_size *s = sizes;
    while (s && s->font != font)
        s = s->next;
    if (!face)
        return NULL;
    fallback_touch();
    if (!s) {
        s = rv_alloc(self, sizeof *s);
        if (!s)
            return NULL;
        if (FT_New_Size(face, &s->size)) {
            rv_free(self, s);
            return NULL;
        }
        FT_Activate_Size(s->size);
        if (FT_Set_Char_Size(face, RV_FIELD(font, ScalableFont_char_width, int32_t),
                             RV_FIELD(font, ScalableFont_char_height, int32_t),
                             RV_FIELD(font, ScalableFont_hres, uint32_t),
                             RV_FIELD(font, ScalableFont_vres, uint32_t))) {
            FT_Done_Size(s->size);
            rv_free(self, s);
            return NULL;
        }
        s->font = font;
        s->file = file;
        s->next = sizes;
        sizes = s;
    }
    void *slot = RV_FIELD(face, FT_Face_glyph, void *);
    if (loaded_size == s && loaded_rank == rank)
        return slot;
    loaded_size = NULL;
    glyph = FT_Get_Char_Index(face, lacking_character(lacking[file], rank));
    /* Load flag 2, no hinting, as Apple loads its own glyphs. */
    if (!glyph || FT_Activate_Size(s->size) || FT_Load_Glyph(face, glyph, 2) ||
        FT_Render_Glyph(slot, 0))
        return NULL;
    loaded_size = s;
    loaded_rank = rank;
    return slot;
}

/* Apple draws a glyph into a scratch bitmap of Font_max_advance by the line
 * height and one row, and copies every row of FreeType's bitmap. */
static int room_width(const void *font)
{
    return RV_FIELD(font, Font_max_advance, int16_t);
}

static int room_height(const void *font)
{
    return RV_FIELD(font, Font_ascent, int16_t) + RV_FIELD(font, Font_descent, int16_t) + 1;
}

uint32_t fonts_glyph_index(uint32_t font, uint32_t character, const void *next)
{
    uint32_t index = rv_hook_next(next, font, character, 0, 0, 0, 0);
    int file = theme_of((const void *)font);
    if (file < 0)
        return index;
    /* Helvetica's wide letters fit two line heights. A narrow theme font's
     * own advance leaves less. Apple looks up its characters before it makes
     * the bitmap. */
    int wide = 2 * room_height((const void *)font);
    if (room_width((const void *)font) < wide)
        RV_FIELD(font, Font_max_advance, int16_t) = (int16_t)wide;
    if (index)
        return index;
    int rank = lacking_rank(lacking[file], character);
    if (rank >= 0 && theme_glyphs[file] + (uint32_t)rank < FALLBACK_LIMIT)
        index = theme_glyphs[file] + (uint32_t)rank;
    return index;
}

/* The slot with glyph `index` of `font` rendered, the theme's or the
 * fallback's; NULL when it fails and for a bitmap of less than a byte per
 * pixel, as fonts embed them. */
static void *glyph_slot(const void *font, int file, uint32_t index)
{
    uint8_t metrics[GlyphMetrics_bytes];
    void *slot = NULL;
    if (index >= theme_glyphs[file])
        slot = render(font, file, index - theme_glyphs[file]);
    else if (ScalableFont_GetGlyphMetrics((void *)font, index, metrics))
        slot = RV_FIELD(theme_face[file], FT_Face_glyph, void *);
    if (slot && RV_FIELD(slot, FT_GlyphSlot_bitmap_pitch, int32_t) <
                    RV_FIELD(slot, FT_GlyphSlot_bitmap_width, int32_t))
        return NULL;
    return slot;
}

/* The part of `slot`'s bitmap that fits the scratch bitmap: a taller glyph
 * loses rows at its top, a wider one columns at its right. */
struct part {
    int width, rows, skip;
};

static struct part glyph_part(const void *font, const void *slot)
{
    struct part part = {RV_FIELD(slot, FT_GlyphSlot_bitmap_width, int32_t),
                        RV_FIELD(slot, FT_GlyphSlot_bitmap_rows, int32_t), 0};
    int width = room_width(font), height = room_height(font);
    if (part.width > width)
        part.width = width;
    if (part.rows > height) {
        part.skip = part.rows - height;
        part.rows = height;
    }
    return part;
}

uint32_t fonts_glyph_metrics(uint32_t font, uint32_t index, uint32_t out, const void *next)
{
    int file = theme_of((const void *)font);
    if (file < 0 || index >= FALLBACK_LIMIT)
        return rv_hook_next(next, font, index, out, 0, 0, 0);
    void *slot = glyph_slot((const void *)font, file, index);
    if (!slot)
        return 0;
    struct part part = glyph_part((const void *)font, slot);
    int top = RV_FIELD(slot, FT_GlyphSlot_bitmap_top, int32_t) - part.skip;
    int ascent = RV_FIELD(font, Font_ascent, int16_t);
    int descent = RV_FIELD(font, Font_descent, int16_t);
    /* Keep a fallback glyph inside the theme font's line box. */
    if (index >= theme_glyphs[file] && part.rows <= ascent + descent) {
        if (top > ascent)
            top = ascent;
        if (part.rows - top > descent)
            top = part.rows - descent;
    }
    uint8_t *metrics = (uint8_t *)out;
    memset(metrics, 0, GlyphMetrics_bytes);
    RV_FIELD(metrics, GlyphMetrics_width, uint32_t) = (uint32_t)part.width;
    RV_FIELD(metrics, GlyphMetrics_height, uint32_t) = (uint32_t)part.rows;
    RV_FIELD(metrics, GlyphMetrics_advance, int16_t) =
        (int16_t)((RV_FIELD(slot, FT_GlyphSlot_advance_x, int32_t) + 32) >> 6);
    RV_FIELD(metrics, GlyphMetrics_left, int16_t) =
        (int16_t)RV_FIELD(slot, FT_GlyphSlot_bitmap_left, int32_t);
    RV_FIELD(metrics, GlyphMetrics_top, int16_t) = (int16_t)top;
    return 1;
}

uint32_t fonts_glyph_render(uint32_t font, uint32_t unused, uint32_t index, uint32_t dest,
                            const void *next, uint32_t stride)
{
    int file = theme_of((const void *)font);
    if (file < 0 || index >= FALLBACK_LIMIT)
        return rv_hook_next(next, font, unused, index, dest, stride, 0);
    void *slot = glyph_slot((const void *)font, file, index);
    if (!slot)
        return 0;
    struct part part = glyph_part((const void *)font, slot);
    int pitch = RV_FIELD(slot, FT_GlyphSlot_bitmap_pitch, int32_t);
    const uint8_t *from = RV_FIELD(slot, FT_GlyphSlot_bitmap_buffer, const uint8_t *);
    if (part.width > (int)stride)
        return 0;
    for (int row = 0; row < part.rows; row++)
        memcpy((uint8_t *)dest + row * stride, from + (part.skip + row) * pitch,
               (size_t)part.width);
    return 1;
}
