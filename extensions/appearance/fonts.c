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
 * in the font's own strikes. The faces close before disk mode unmounts the
 * firmware's volume. */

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
/* Whether a font of that theme has opened, and the header checksum of the
 * file it came from: after disk mode a changed file stays closed, since
 * Apple's strikes hold the glyph indices of the old one. */
static int drawing;
static uint32_t boot_crc;
/* Whether the hooks are bound. */
static int bound;
/* Scripts' glyph indices start here; fallback indices stay below. */
#define FALLBACK_LIMIT 0x6000
/* A theme font refused after disk mode: Helvetica draws until the fonts
 * reopen. */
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
};
static struct fallback_size *sizes;

/* An FT_StreamRec over `bytes` of the theme file from `base`. */
struct font_stream {
    uint8_t record[FT_Stream_bytes];
    struct rv_file *file;
    uint32_t base;
};

/* Bound for a session that draws a theme's fonts. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_RAW_SITE(0), fonts_open_face),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphIndex_slot, fonts_glyph_index),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_GetGlyphMetrics_slot, fonts_glyph_metrics),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_RenderGlyph_slot, fonts_glyph_render),
    RV_HOOK_FILTER(RV_SITE_System_PrepareDiskMode_FontCacheCloseAll_call, fonts_close_all),
};

/* The fallback faces close, their sizes with them. */
static void fallback_close(void)
{
    for (int file = 0; file < FONT_COUNT; file++) {
        if (fallback[file])
            FT_Done_Face(fallback[file]);
        fallback[file] = NULL;
        theme_face[file] = NULL;
    }
    while (sizes) {
        struct fallback_size *s = sizes;
        sizes = s->next;
        rv_free(self, s);
    }
}

void fonts_use(const char *id)
{
    fallback_close();
    uint32_t n = 0;
    while (n < RVT_ID_BYTES - 1 && id[n])
        n++;
    memset(boot_id, 0, sizeof boot_id);
    memcpy(boot_id, id, n);
    drawing = refused = 0;
    if (bound == !!boot_id[0])
        return;
    bound = !bound;
    for (uint32_t i = 0; i < sizeof hooks / sizeof *hooks; i++) {
        if (bound)
            rv_hook_bind(self, &hooks[i]);
        else
            rv_hook_unbind(self, &hooks[i]);
    }
}

void fonts_boot(const char *id, int theme_font)
{
    fonts_use(theme_font ? id : "");
}

const char *fonts_drawn(void)
{
    return refused ? "" : boot_id;
}

const char *fonts_wanted(void)
{
    const struct look *active = look_active();
    int theme = rv_setting_get_int(self, KEY_FONT) == FONT_THEME &&
                (active->fonts & 1u << FONT_REGULAR);
    return theme ? active->id : "";
}

/* Theme with a theme without fonts says so. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    if (value == FONT_THEME && !(look_active()->fonts & 1u << FONT_REGULAR))
        return rv_text(self, RV_TEXT(font, not_in_theme));
    return NULL;
}

/* FT_Stream read: with count 0 a seek, 0 when it worked; else the bytes read. */
static unsigned long stream_read(void *stream, unsigned long offset, unsigned char *buffer,
                                 unsigned long count)
{
    struct font_stream *s = stream;
    uint32_t got = 0;
    int placed = rv_file_seek(self, s->file, s->base + offset) == RV_OK;
    if (!count)
        return !placed;
    if (placed)
        rv_file_read(self, s->file, buffer, count, &got);
    return got;
}

/* FT_Stream close: FreeType leaves an outside stream's record to its owner. */
static void stream_close(void *stream)
{
    struct font_stream *s = stream;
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

/* The theme's font `font` opened as `*face`; 0 when the theme lacks it or
 * FreeType refuses it. */
static int open_theme_font(void *library, int font, void **face)
{
    struct font_stream *s = rv_alloc(self, sizeof *s);
    uint32_t bytes, crc;
    if (!s)
        return 0;
    memset(s, 0, sizeof *s);
    if (!theme_font(boot_id, (uint32_t)font, &s->file, &s->base, &bytes, &crc)) {
        rv_free(self, s);
        return 0;
    }
    if (drawing && crc != boot_crc) {
        refused = 1;
        rv_file_close(self, s->file);
        rv_free(self, s);
        return 0;
    }
    RV_FIELD(s->record, FT_Stream_size, uint32_t) = bytes;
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
    drawing = 1;
    boot_crc = crc;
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
    if (font >= 0)
        theme_face[font] = NULL;
    if (font >= 0 && open_theme_font((void *)library, font, (void **)face)) {
        theme_face[font] = *(void **)face;
        theme_glyphs[font] = RV_FIELD(theme_face[font], FT_Face_num_glyphs, uint32_t);
        return 0;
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
        s->next = sizes;
        sizes = s;
    }
    void *slot = RV_FIELD(face, FT_Face_glyph, void *);
    /* Load flag 2, no hinting, as Apple loads its own glyphs. */
    if (FT_Activate_Size(s->size) || FT_Load_Glyph(face, glyph, 2) || FT_Render_Glyph(slot, 0))
        return NULL;
    return slot;
}

/* The fallback glyph behind `index` of `font`, else -1. */
static int fallback_glyph(const void *font, uint32_t index, int *file)
{
    *file = theme_of(font);
    if (*file < 0 || index < theme_glyphs[*file] || index >= FALLBACK_LIMIT)
        return -1;
    return (int)(index - theme_glyphs[*file]);
}

uint32_t fonts_glyph_index(uint32_t font, uint32_t character, const void *next)
{
    uint32_t index = rv_hook_next(next, font, character, 0, 0, 0, 0);
    int file = index ? -1 : theme_of((const void *)font);
    void *face = file < 0 ? NULL : helvetica(file);
    uint32_t glyph = face ? FT_Get_Char_Index(face, character) : 0;
    if (glyph && theme_glyphs[file] + glyph < FALLBACK_LIMIT)
        index = theme_glyphs[file] + glyph;
    return index;
}

uint32_t fonts_glyph_metrics(uint32_t font, uint32_t index, uint32_t out, const void *next)
{
    int file, glyph = fallback_glyph((const void *)font, index, &file);
    if (glyph < 0)
        return rv_hook_next(next, font, index, out, 0, 0, 0);
    void *slot = render((const void *)font, file, (uint32_t)glyph);
    if (!slot)
        return 0;
    int height = RV_FIELD(slot, FT_GlyphSlot_bitmap_rows, int32_t);
    int top = RV_FIELD(slot, FT_GlyphSlot_bitmap_top, int32_t);
    int ascent = RV_FIELD(font, Font_ascent, int16_t);
    int descent = RV_FIELD(font, Font_descent, int16_t);
    /* Keep the glyph inside the theme font's line box. */
    if (ascent > 0 && descent >= 0 && height <= ascent + descent) {
        if (top > ascent)
            top = ascent;
        if (height - top > descent)
            top = height - descent;
    }
    uint8_t *metrics = (uint8_t *)out;
    memset(metrics, 0, GlyphMetrics_bytes);
    RV_FIELD(metrics, GlyphMetrics_width, uint32_t) =
        (uint32_t)RV_FIELD(slot, FT_GlyphSlot_bitmap_width, int32_t);
    RV_FIELD(metrics, GlyphMetrics_height, uint32_t) = (uint32_t)height;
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
    int file, glyph = fallback_glyph((const void *)font, index, &file);
    if (glyph < 0)
        return rv_hook_next(next, font, unused, index, dest, stride, 0);
    void *slot = render((const void *)font, file, (uint32_t)glyph);
    if (!slot)
        return 0;
    int rows = RV_FIELD(slot, FT_GlyphSlot_bitmap_rows, int32_t);
    int width = RV_FIELD(slot, FT_GlyphSlot_bitmap_width, int32_t);
    int pitch = RV_FIELD(slot, FT_GlyphSlot_bitmap_pitch, int32_t);
    const uint8_t *from = RV_FIELD(slot, FT_GlyphSlot_bitmap_buffer, const uint8_t *);
    if (width > (int)stride || pitch < width)
        return 0;
    for (int row = 0; row < rows; row++)
        memcpy((uint8_t *)dest + row * stride, from + row * pitch, (size_t)width);
    return 1;
}

/* System_PrepareDiskMode_FontCacheCloseAll_call: Apple closes its faces,
 * the theme's among them; the fallback faces close too. */
uint32_t fonts_close_all(const void *next)
{
    fallback_close();
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}
