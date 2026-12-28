/* SPDX-License-Identifier: GPL-3.0-only */

/* The menus' words in the language of the iPod, and the menus drawn with the
 * engine's font. The font of the eApp SDK has no accents. */

#define WORD_TABLE /* words.h has it for this file */
#include "shell.h"

#include <string.h>

#include "games/arcade/core_textfont.h"

#define GLYPH_ROWS 11 /* the last of the font's 12 is empty for letters */
#define FIRST_PLAIN 0x20
#define LAST_PLAIN 0x7e
#define INSET 4 /* from the edges of the screen, in font pixels */
#define GAP 4   /* between a label and its value */
#define DIM 0x8410
#define WHITE 0xffff
#define BLACK 0

/* ---- words ------------------------------------------------------------------ */

static unsigned language; /* 0 is English */

void words_start(void)
{
    const char *locale = eapp_language();
    language = 0;
    for (unsigned i = 1; locale && i < sizeof languages / sizeof languages[0]; i++) {
        const char *name = languages[i].locale;
        const size_t length = strlen(name);
        if (!strcmp(name, locale)) {
            language = i;
            return;
        }
        if (!strncmp(name, locale, length) && locale[length] == '_')
            language = i;
    }
}

const char *word(enum word which)
{
    const char *text = languages[language].words[which];
    return text ? text : languages[0].words[which];
}

/* arcade_host.translate: an English word of the engine's dialogs or a cart. */
const char *words_translate(void *ctx, const char *english)
{
    (void)ctx;
    for (int i = 0; language && i < WORDS; i++)
        if (!strcmp(languages[0].words[i], english))
            return word(i);
    return NULL;
}

/* ---- letters ---------------------------------------------------------------- */

/* The next character of UTF-8 text, 0 at the end. A stray byte counts as one. */
static uint32_t next_character(const char **text)
{
    const uint8_t *at = (const uint8_t *)*text;
    const uint8_t lead = *at;
    if (!lead)
        return 0;
    const int more = lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : lead >= 0xc0 ? 1 : 0;
    uint32_t code = more ? lead & (0x3f >> more) : lead;
    at++;
    for (int i = 0; i < more && (*at & 0xc0) == 0x80; i++)
        code = code << 6 | (*at++ & 0x3f);
    *text = (const char *)at;
    return code;
}

static const uint8_t *glyph_of(uint32_t code)
{
    if (code >= FIRST_PLAIN && code <= LAST_PLAIN)
        return textfont_glyph[code - FIRST_PLAIN];
    int low = 0, high = TEXTFONT_CORE - 1;
    while (low <= high) {
        const int middle = (low + high) / 2;
        if (textfont_cp[middle] == code)
            return textfont_glyph[middle];
        if (textfont_cp[middle] < code)
            low = middle + 1;
        else
            high = middle - 1;
    }
    return textfont_glyph['?' - FIRST_PLAIN];
}

/* The width of the first `bytes` of the text. */
static int width_of(const char *text, size_t bytes, int scale)
{
    const char *end = text + bytes;
    int width = 0;
    while (text < end && *text)
        width += glyph_of(next_character(&text))[0];
    return width * scale;
}

static void draw_glyph_at(const struct eapp_framebuffer *fb, int x, int y,
                          const uint8_t *rows, uint16_t color, int scale)
{
    for (int row = 0; row < GLYPH_ROWS; row++)
        for (int from = 0; from < 8; from++) {
            int to = from;
            while (to < 8 && rows[row] & 0x80 >> to)
                to++;
            if (to > from)
                eapp_fill_rect(fb, x + from * scale, y + row * scale,
                               (to - from) * scale, scale, color);
            from = to;
        }
}

static void draw_bytes(const struct eapp_framebuffer *fb, int x, int y,
                       const char *text, size_t bytes, uint16_t color, int scale)
{
    const char *end = text + bytes;
    while (text < end && *text && x < (int)fb->width) {
        const uint8_t *glyph = glyph_of(next_character(&text));
        draw_glyph_at(fb, x, y, glyph + 1, color, scale);
        x += glyph[0] * scale;
    }
}

void letters_draw(const struct eapp_framebuffer *fb, int x, int y, int width,
                  const char *text, uint16_t color, int scale, enum eapp_align align)
{
    struct eapp_framebuffer part = *fb;
    const size_t bytes = strlen(text);
    const int room = width - width_of(text, bytes, scale);
    if (room > 0 && align != EAPP_ALIGN_LEFT)
        x += align == EAPP_ALIGN_RIGHT ? room : room / 2;
    /* A text wider than its place ends at the place's right edge. */
    if (room < 0 && x + width < (int)part.width)
        part.width = x + width > 0 ? (uint32_t)(x + width) : 0;
    draw_bytes(&part, x, y, text, bytes, color, scale);
}

/* The bytes of `text` that fit in a line, broken at a space where one is.
 * `next` is where the line after it starts, NULL after the last. */
static size_t line_of(const char *text, int width, int scale, const char **next)
{
    const char *at = text, *space = NULL;
    int used = 0;
    while (*at && *at != '\n') {
        const char *start = at;
        const uint32_t code = next_character(&at);
        used += glyph_of(code)[0] * scale;
        if (code == ' ')
            space = start;
        else if (used > width && start > text) {
            const char *end = space ? space : start;
            for (*next = end; **next == ' ';)
                ++*next;
            return (size_t)(end - text);
        }
    }
    *next = *at && at[1] ? at + 1 : NULL;
    return (size_t)(at - text);
}

/* Returns the lines; draws them when `fb` is set. A line break at the end adds none. */
int letters_draw_wrapped(const struct eapp_framebuffer *fb, int x, int y, int width,
                         const char *text, uint16_t color, int scale)
{
    int lines = 0;
    while (text && *text) {
        const char *next;
        const size_t bytes = line_of(text, width, scale, &next);
        if (fb)
            draw_bytes(fb, x, y + lines * GLYPH_ROWS * scale, text, bytes, color,
                       scale);
        lines++;
        text = next;
    }
    return lines;
}

/* ---- the screens of eapp_ui ------------------------------------------------- */

void menu_draw(struct eapp_menu *menu, const struct eapp_framebuffer *fb)
{
    const int scale = (int)menu->scale, height = EAPP_MENU_ROW_HEIGHT * scale;
    const int inset = INSET * scale, width = (int)fb->width - 2 * inset;
    const int text_y = (height - GLYPH_ROWS * scale) / 2;
    int y = 0;
    eapp_clear(fb, BLACK);
    if (menu->title) {
        letters_draw(fb, inset, text_y, width, menu->title, DIM, scale,
                     EAPP_ALIGN_LEFT);
        y = height;
    }
    const unsigned rows = (fb->height - (unsigned)y) / (unsigned)height;
    if (menu->selected < menu->first)
        menu->first = menu->selected;
    else if (menu->selected >= menu->first + rows)
        menu->first = menu->selected - rows + 1;
    for (unsigned i = menu->first; i < menu->count && i < menu->first + rows; i++) {
        const struct eapp_menu_item *item = &menu->items[i];
        const int on_bar = i == menu->selected;
        const uint16_t ink = on_bar ? BLACK : WHITE;
        int room = width;
        if (on_bar)
            eapp_fill_rect(fb, 0, y, (int)fb->width, height, WHITE);
        if (item->value) {
            letters_draw(fb, inset, y + text_y, width, item->value, ink, scale,
                         EAPP_ALIGN_RIGHT);
            room -= width_of(item->value, strlen(item->value), scale) + GAP * scale;
        }
        if (room > 0)
            letters_draw(fb, inset, y + text_y, room, item->label, ink, scale,
                         EAPP_ALIGN_LEFT);
        y += height;
    }
}

static int page_lines(const struct eapp_page *page, const struct eapp_framebuffer *fb,
                      int y, int width)
{
    const int scale = (int)page->scale;
    int lines = 0;
    for (unsigned i = 0; i < page->count; i++) {
        const struct eapp_page_block *block = &page->blocks[i];
        lines += letters_draw_wrapped(fb, INSET * scale, y + lines * GLYPH_ROWS * scale,
                                      width, block->text, block->heading ? DIM : WHITE,
                                      scale) +
                 1;
    }
    return lines ? lines - 1 : 0;
}

void page_draw(struct eapp_page *page, const struct eapp_framebuffer *fb)
{
    const int scale = (int)page->scale, inset = INSET * scale;
    const int height = GLYPH_ROWS * scale, width = (int)fb->width - 2 * inset;
    eapp_clear(fb, BLACK);
    page->lines = (unsigned)page_lines(page, NULL, 0, width);
    page->shown = (fb->height - (unsigned)inset) / (unsigned)height;
    const int beyond = (int)page->lines - (int)page->shown;
    if (page->offset > beyond)
        page->offset = beyond > 0 ? beyond : 0;
    /* Whole lines only: what is scrolled off ends at the top inset. */
    struct eapp_framebuffer part = *fb;
    part.pixels += (unsigned)inset * fb->stride_pixels;
    part.height = page->shown * (unsigned)height;
    page_lines(page, &part, -page->offset * height, width);
}

void table_draw(const struct eapp_table *table, const struct eapp_framebuffer *fb)
{
    const int scale = (int)table->scale, inset = INSET * scale;
    /* Ten ranks fit. Only the accents of capitals reach into the row above. */
    const int height = 10 * scale - 1, text_y = height - GLYPH_ROWS * scale;
    int y = EAPP_MENU_ROW_HEIGHT * scale;
    eapp_clear(fb, BLACK);
    letters_draw(fb, inset, (y - GLYPH_ROWS * scale) / 2, (int)fb->width - 2 * inset,
                 table->title, WHITE, scale, EAPP_ALIGN_LEFT);
    for (int row = -1; row < (int)table->rows && y + height <= (int)fb->height; row++) {
        const int on_bar = row >= 0 && row == table->highlighted;
        const uint16_t ink = row < 0 ? DIM : on_bar ? BLACK : WHITE;
        if (on_bar)
            eapp_fill_rect(fb, 0, y, (int)fb->width, height, WHITE);
        for (unsigned i = 0; i < table->column_count; i++) {
            const struct eapp_table_column *column = &table->columns[i];
            const char *cell =
                row < 0 ? column->heading
                        : table->cells[(unsigned)row * table->column_count + i];
            letters_draw(fb, column->x, y + text_y, (int)column->width, cell, ink,
                         scale, column->align);
        }
        y += height;
    }
}
