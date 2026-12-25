/* SPDX-License-Identifier: GPL-3.0-only */

/* Theme fonts. A theme file can hold a regular and a bold font; they draw the
 * text Apple draws in Helvetica and Helvetica Bold. FontFile_Construct opens a
 * font file with FT_New_Face when its first font opens. For Helvetica.ttf and
 * HelveticaBold.ttf this hook opens the theme's font with FT_Open_Face on a
 * stream over its section of the theme file. FreeType reads the stream while
 * Apple builds glyphs, on the UI task, and closes it with the face, before
 * disk mode unmounts the volumes. The theme and the Font setting decide at
 * load; a later change reopens the fonts in the switch module.
 *
 * A character the theme's font lacks draws in Helvetica. Its glyph index
 * counts on from the theme font's last glyph into a Helvetica face of the
 * extension's own, opened on the first such character beside Apple's three
 * font files, with an FT_Size per font at that font's size. Those glyphs land
 * in the font's own strikes. The fallback face closes with the theme's: an
 * open font file keeps disk mode from unmounting the firmware's volume. */

#include "fonts.h"
#include "ext.h"
#include "look.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "theme.h"
#include <stddef.h>

const rv_text_id font_labels[2] = {RV_TEXT(theme), RV_TEXT(font, helvetica)};
const rv_text_id font_captions[2] = {RV_TEXT(font, use_theme), RV_TEXT(font, use_helvetica)};

static const char *const files[FONT_COUNT] = {"Helvetica.ttf", "HelveticaBold.ttf"};
/* The theme whose fonts draw; empty for Helvetica. */
static char boot_id[RVT_ID_BYTES];
/* Bit per font file: it has opened since fonts_use. crc is the checksum of
 * the theme's font it opened on, 0 for Helvetica. A file that would open on
 * another font after disk mode opens on Helvetica: Apple's permanent strikes
 * hold the glyph indices of the first one. */
static uint32_t opened;
static uint32_t opened_crc[FONT_COUNT];
/* Whether the hooks are bound. */
static int bound;
/* Scripts' glyph indices start here; fallback indices stay below. */
#define FALLBACK_LIMIT 0x6000
/* A font file opened on another font than its strikes came from: letters are
 * wrong until the fonts reopen. */
static int refused;
/* Per font file: the theme's face and its glyph count while open, Apple's
 * path of the Helvetica file, and the fallback face over it. */
static void *theme_face[FONT_COUNT];
static uint32_t theme_glyphs[FONT_COUNT];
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
static uint32_t loaded_glyph;

/* An FT_StreamRec over `bytes` of the theme file from `base`. */
struct font_stream {
    uint8_t record[FT_Stream_bytes];
    struct rv_file *file;
    uint32_t base;
    uint32_t at; /* the file's position from `base` */
    int font;
};

/* Bound while a theme's fonts draw. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_RAW_SITE(0), fonts_open_face),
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

void fonts_use(const char *id)
{
    uint32_t n = 0;
    while (n < RVT_ID_BYTES - 1 && id[n])
        n++;
    memset(boot_id, 0, sizeof boot_id);
    memcpy(boot_id, id, n);
    opened = 0;
    refused = 0;
    if (bound == !!boot_id[0])
        return;
    bound = !bound;
    for (uint32_t i = 0; i < sizeof hooks / sizeof *hooks; i++) {
        if (!bound)
            rv_hook_unbind(self, &hooks[i]);
        else if (rv_hook_bind(self, &hooks[i]) != RV_OK)
            rv_log_error(self, "font hook %u not bound", (unsigned)i);
    }
}

void fonts_boot(const char *id, int theme_font)
{
    fonts_use(theme_font ? id : "");
}

int fonts_drawn(const char *id)
{
    return !refused && !strcmp(id, boot_id);
}

int fonts_streamed(void)
{
    return boot_id[0] != 0;
}

const char *fonts_wanted(void)
{
    const struct look *active = look_active();
    int theme = rv_setting_get_int(self, KEY_FONT) == FONT_THEME &&
                (active->fonts & 1u << FONT_REGULAR);
    return theme ? active->id : "";
}

/* A font change that failed says so, and Theme with a theme without fonts. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    const char *problem = look_problem(PANE_FONT);
    if (problem)
        return problem;
    if (value == FONT_THEME && !(look_active()->fonts & 1u << FONT_REGULAR))
        return rv_text(self, RV_TEXT(font, not_in_theme));
    return NULL;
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

/* Theme face `face` takes the line metrics of Apple's Helvetica at `path`,
 * scaled to its own units per em: FT_Set_Char_Size makes the size's ascent
 * and descent from them, ScalableFont_Init places every baseline by those,
 * and it takes the line gap as max_advance_height less height. */
static void helvetica_metrics(void *library, const char *path, void *face)
{
    void *stock;
    if (FT_New_Face(library, path, 0, &stock))
        return;
    int32_t from = RV_FIELD(stock, FT_Face_units_per_EM, uint16_t);
    int32_t to = RV_FIELD(face, FT_Face_units_per_EM, uint16_t);
    if (from && to) {
        RV_FIELD(face, FT_Face_ascender, int16_t) =
            (int16_t)(RV_FIELD(stock, FT_Face_ascender, int16_t) * to / from);
        RV_FIELD(face, FT_Face_descender, int16_t) =
            (int16_t)(RV_FIELD(stock, FT_Face_descender, int16_t) * to / from);
        RV_FIELD(face, FT_Face_height, int16_t) =
            (int16_t)(RV_FIELD(stock, FT_Face_height, int16_t) * to / from);
        RV_FIELD(face, FT_Face_max_advance_height, int16_t) =
            (int16_t)(RV_FIELD(stock, FT_Face_max_advance_height, int16_t) * to / from);
    }
    FT_Done_Face(stock);
}

/* The theme's font `font` opened as `*face`, its checksum in `*crc`; 0 when
 * the theme lacks it, FreeType refuses it, or the file opened on another font
 * before. */
static int open_theme_font(void *library, int font, void **face, uint32_t *crc)
{
    struct font_stream *s = rv_alloc(self, sizeof *s);
    struct section place;
    if (!s)
        return 0;
    memset(s, 0, sizeof *s);
    if (!theme_font(boot_id, (uint32_t)font, &s->file, &place)) {
        rv_free(self, s);
        return 0;
    }
    s->base = place.offset;
    *crc = place.crc;
    if (opened & 1u << font && *crc != opened_crc[font]) {
        refused = 1;
        rv_file_close(self, s->file);
        rv_free(self, s);
        return 0;
    }
    s->at = 0xffffffffu;
    s->font = font;
    RV_FIELD(s->record, FT_Stream_size, uint32_t) = place.bytes;
    RV_FIELD(s->record, FT_Stream_read, void *) = (void *)stream_read;
    RV_FIELD(s->record, FT_Stream_close, void *) = (void *)stream_close;
    uint8_t args[FT_Open_Args_bytes];
    memset(args, 0, sizeof args);
    RV_FIELD(args, FT_Open_Args_flags, uint32_t) = FT_OpenFlag_Stream;
    RV_FIELD(args, FT_Open_Args_stream, void *) = s;
    /* FreeType closes the stream of a failed open. stream_close frees it. */
    if (FT_Open_Face(library, args, 0, face))
        return 0;
    helvetica_metrics(library, helvetica_path[font], *face);
    return 1;
}

/* FontFile_Construct_FT_New_Face_call: (library, path, face index, face). */
uint32_t fonts_open_face(uint32_t library, uint32_t path, uint32_t index, uint32_t face,
                         const void *next)
{
    int font = boot_id[0] && !index ? fonts_file((const char *)path) : -1;
    if (font >= 0) {
        uint32_t n = 0;
        for (const char *c = (const char *)path; *c && n < sizeof helvetica_path[0] - 1; c++)
            helvetica_path[font][n++] = *c;
        helvetica_path[font][n] = 0;
    }
    if (font >= 0) {
        uint32_t crc = 0;
        int theme = open_theme_font((void *)library, font, (void **)face, &crc);
        theme_face[font] = theme ? *(void **)face : NULL;
        if (!theme)
            crc = 0;
        if (!(opened & 1u << font))
            opened_crc[font] = crc;
        else if (crc != opened_crc[font])
            refused = 1;
        opened |= 1u << font;
        if (theme) {
            theme_glyphs[font] = RV_FIELD(theme_face[font], FT_Face_num_glyphs, uint32_t);
            return 0;
        }
    }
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

/* Fallback glyph `glyph` of `font` loaded and rendered in its face's slot at
 * the font's size; NULL when it fails. */
static void *render(const void *font, int file, uint32_t glyph)
{
    void *face = helvetica(file);
    struct fallback_size *s = sizes;
    while (s && s->font != font)
        s = s->next;
    if (!face)
        return NULL;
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
    if (loaded_size == s && loaded_glyph == glyph)
        return slot;
    loaded_size = NULL;
    /* Load flag 2, no hinting, as Apple loads its own glyphs. */
    if (FT_Activate_Size(s->size) || FT_Load_Glyph(face, glyph, 2) || FT_Render_Glyph(slot, 0))
        return NULL;
    loaded_size = s;
    loaded_glyph = glyph;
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
    void *face = index ? NULL : helvetica(file);
    uint32_t glyph = face ? FT_Get_Char_Index(face, character) : 0;
    if (glyph && theme_glyphs[file] + glyph < FALLBACK_LIMIT)
        index = theme_glyphs[file] + glyph;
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
