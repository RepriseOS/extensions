/* SPDX-License-Identifier: GPL-3.0-only */

/* A text view with a vertical alignment measures its whole text again on
 * every draw, and a text page measures each paragraph several times when it
 * opens. Each measured character asks the font for its glyph index, then takes
 * and releases the glyph cache's lock. A 24,000-byte licence text costs about
 * 38 million instructions per frame that way.
 *
 * This keeps the heights of the last texts and the advances of the last
 * characters. Both empty when a scalable font opens, closes or loads, or when
 * a font's glyph strikes change. Only the UI task reads and fills them.
 * Another task gets Apple's measuring. */

#include "osos-2.0.5.h"
#include "../fix.h"

/* The bit of a context's font flags that measures lower case letters as
 * capitals, Font_GetCharAdvance's last argument. */
enum { FLAG_UPPER_CASE = 8 };

enum { HEIGHTS = 16, ADVANCES = 256, FONTS = 16 };

struct height {
    uint32_t hash, bytes, font[2], flags;
    int width, line_gap, height;
};

static struct height heights[HEIGHTS];
/* A character, the number of its font from bit 16 and its advance from bit 24. The
 * numbers start at 1. An advance that takes more than 8 bits is not kept. */
static uint32_t advances[ADVANCES];
/* The fonts by number. The low bit of a font word is a style flag. */
static uint32_t fonts[FONTS][2];
static uint32_t font_count, last_font;
static uint32_t next_height, ui_task;
/* Font changes, counted by any task, and the count the tables are from. */
static volatile uint32_t changes = 1;
static uint32_t tables_from;

static void forget_advances(void)
{
    font_count = last_font = 0;
    for (uint32_t i = 0; i < ADVANCES; i++)
        advances[i] = 0;
}

/* Whether the UI task runs, with outdated entries gone. */
static int ready(void)
{
    if (Kernel_GetCurrentTask_thunk() != ui_task)
        return 0;
    if (tables_from != changes) {
        tables_from = changes;
        for (uint32_t i = 0; i < HEIGHTS; i++)
            heights[i].bytes = 0;
        forget_advances();
    }
    return 1;
}

static int on_measure(void *context, const char *text, int width, int line_gap,
                      const void *next)
{
    if (!text || !ready())
        return (int)rv_hook_next(next, (uint32_t)context, (uint32_t)text,
                                 (uint32_t)width, (uint32_t)line_gap, 0, 0);
    const uint32_t *font = &RV_FIELD(context, GraphicsContext_font, uint32_t);
    uint32_t flags = RV_FIELD(context, GraphicsContext_font_flags, uint8_t);
    uint32_t hash = 0x811c9dc5, bytes = 0, before = changes;
    for (; text[bytes]; bytes++)
        hash = (hash ^ (uint8_t)text[bytes]) * 0x01000193;
    for (uint32_t i = 0; bytes && i < HEIGHTS; i++) {
        const struct height *h = &heights[i];
        if (h->bytes == bytes && h->hash == hash && h->width == width &&
            h->line_gap == line_gap && h->font[0] == font[0] && h->font[1] == font[1] &&
            h->flags == flags)
            return h->height;
    }
    int height = (int)rv_hook_next(next, (uint32_t)context, (uint32_t)text,
                                   (uint32_t)width, (uint32_t)line_gap, 0, 0);
    if (bytes && before == changes) {
        heights[next_height] = (struct height){
            hash, bytes, {font[0], font[1]}, flags, width, line_gap, height};
        next_height = (next_height + 1) % HEIGHTS;
    }
    return height;
}

/* Apple's decoder: one to three bytes, 0 for a longer sequence. */
static uint32_t decode(const uint8_t **at)
{
    const uint8_t *s = *at;
    uint32_t c = s[0];
    if (!(c & 0x80)) {
        *at = s + 1;
        return c;
    }
    if ((c & 0xe0) == 0xc0) {
        *at = s + 2;
        return (c & 0x1f) << 6 | (s[1] & 0x3f);
    }
    *at = s + 3;
    return (c & 0xf0) == 0xe0 ? (c & 0xf) << 12 | (s[1] & 0x3f) << 6 | (s[2] & 0x3f)
                              : 0;
}

/* The font's place in `advances`: its number from bit 16. Returns 0 where the table
 * must not be used. */
static uint32_t find_font(const uint32_t *font, uint32_t upper_case)
{
    if (!ready() || upper_case)
        return 0;
    uint32_t i = last_font;
    if (i < font_count && fonts[i][0] == font[0] && fonts[i][1] == font[1])
        return (i + 1) << 16;
    for (i = 0; i < font_count; i++)
        if (fonts[i][0] == font[0] && fonts[i][1] == font[1])
            break;
    if (i == FONTS) {
        forget_advances();
        i = 0;
    }
    if (i == font_count) {
        fonts[i][0] = font[0];
        fonts[i][1] = font[1];
        font_count++;
    }
    last_font = i;
    return (i + 1) << 16;
}

/* What Font_GetCharAdvance answers, from the table when `number` is set. */
static int advance_of(uint32_t c, const uint32_t *font, uint32_t upper_case,
                      uint32_t number)
{
    if (!number)
        return Font_GetCharAdvance(c, font, NULL, upper_case);
    uint32_t key = c | number;
    uint32_t *at = &advances[(c ^ number >> 10) % ADVANCES];
    uint32_t apart = *at ^ key;
    if (!(apart << 8))
        return (int)(apart >> 24);
    uint32_t before = changes;
    int advance = Font_GetCharAdvance(c, font, NULL, upper_case);
    if (before == changes && (uint32_t)advance < 0x100)
        *at = key | (uint32_t)advance << 24;
    return advance;
}

/* How many of `count` characters fit `width`, and their width in *out_width. */
static int fit_width(const char *text, int count, const uint32_t *font, uint32_t flags,
                     int width, int *out_width)
{
    const uint8_t *at = (const uint8_t *)text;
    if (!(font[0] & ~1u))
        return 0; /* no font: Apple leaves *out_width alone */
    uint32_t number = find_font(font, flags & FLAG_UPPER_CASE);
    int fit = 0, sum = 0;
    for (; count > 0; count--, fit++) {
        int advance = advance_of(decode(&at), font, flags & FLAG_UPPER_CASE, number);
        if (sum + advance > width)
            break;
        sum += advance;
    }
    if (out_width)
        *out_width = sum;
    return fit;
}

/* The whole of Apple's function. */
static int on_fit(void *surface, const char *text, int count, const uint32_t *font,
                  const void *next, uint32_t flags, int width, int *out_width)
{
    (void)surface, (void)next;
    return fit_width(text, count, font, flags, width, out_width);
}

/* The first draw of a text places every line of it. The core hands `layout`
 * on: rv_hook_next takes six arguments. A left-aligned line
 * outside the clip only moves the pen, as Apple's drawing would. */
static int on_line(void *context, const char *text, int count, int width,
                   const void *next, uint32_t align, uint32_t unused, void *layout)
{
    int baseline = RV_FIELD(context, GraphicsContext_pen_y, int) +
                   RV_FIELD(context, GraphicsContext_origin_y, int);
    int line = GraphicsContext_GetFontLineHeight(context), drawn = 0;
    if (align != TextAlign_Left || layout ||
        (baseline + line > RV_FIELD(context, GraphicsContext_clip_top, int) &&
         baseline - 2 * line < RV_FIELD(context, GraphicsContext_clip_bottom, int)))
        return (int)rv_hook_next(next, (uint32_t)context, (uint32_t)text,
                                 (uint32_t)count, (uint32_t)width, align, unused);
    fit_width(text, count, &RV_FIELD(context, GraphicsContext_font, uint32_t),
              RV_FIELD(context, GraphicsContext_font_flags, uint8_t), width, &drawn);
    RV_FIELD(context, GraphicsContext_pen_x, int) += drawn;
    return drawn;
}

/* The whole of Apple's function: the width of `count` characters. Apple calls
 * it after each drawn line. */
static int on_width(void *surface, const char *text, int count, const uint32_t *font,
                    const void *next, uint32_t flags)
{
    (void)surface, (void)next;
    const uint8_t *at = (const uint8_t *)text;
    uint32_t number = find_font(font, flags & FLAG_UPPER_CASE);
    int sum = 0;
    for (; count > 0; count--)
        sum += advance_of(decode(&at), font, flags & FLAG_UPPER_CASE, number);
    return sum;
}

/* Counts before and after, so nothing read while the call runs stays. */
static uint32_t on_change(uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                          const void *next)
{
    changes++;
    uint32_t result = rv_hook_next(next, a, b, c, d, 0, 0);
    changes++;
    return result;
}

static uint32_t on_change2(uint32_t a, uint32_t b, const void *next)
{
    return on_change(a, b, 0, 0, next);
}

static uint32_t on_change1(uint32_t a, const void *next)
{
    return on_change(a, 0, 0, 0, next);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_GlyphCache_Build_entry, on_change),
    RV_HOOK_FILTER(RV_SITE_GlyphCache_FreeStrike_entry, on_change2),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_Close_entry, on_change1),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_Open_entry, on_change1),
    RV_HOOK_FILTER(RV_SITE_ScalableFont_Init_entry, on_change2),
    RV_HOOK_FILTER(RV_SITE_Text_FitWidth_entry, on_fit),
    RV_HOOK_FILTER(RV_SITE_Text_MeasureCharacters_entry, on_width),
    RV_HOOK_FILTER(RV_SITE_Text_DrawLine_entry, on_line),
    RV_HOOK_FILTER(RV_SITE_GraphicsContext_MeasureWrappedUtf8_entry, on_measure),
};

const struct fix text_width = FIX(hooks);

void text_width_start(void)
{
    ui_task = Kernel_GetCurrentTask_thunk();
}
