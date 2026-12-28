/* SPDX-License-Identifier: GPL-3.0-only */

/* Host test of text.c and colours.c, with a screen and a player of its own. */

#include "text.c"
#include "colours.c"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/* ---- what they call --------------------------------------------------------- */

static const char *locale;
static enum eapp_music_state state;
static uint32_t key;
static uint64_t track;
static struct eapp_bitmap cover;
static int reads, open_images, open_pictures;

const char *eapp_language(void)
{
    return locale;
}

enum eapp_music_state eapp_music_state(void)
{
    return state;
}

uint32_t music_track_key(void)
{
    return key;
}

uint64_t music_track_id(void)
{
    return track;
}

void fill_sound(void)
{
}

struct eapp_media_image *eapp_media_artwork_find(uint64_t id)
{
    reads++;
    if (!cover.pixels || !id)
        return NULL;
    open_images++;
    return (struct eapp_media_image *)&cover;
}

void eapp_media_image_close(struct eapp_media_image *image)
{
    assert(image);
    open_images--;
}

struct eapp_media_picture *eapp_media_image_load(const struct eapp_media_image *image,
                                                 uint32_t width, uint32_t height)
{
    assert(image && width && height);
    if (!cover.width)
        return NULL;
    open_pictures++;
    return (struct eapp_media_picture *)&cover;
}

const struct eapp_bitmap *
eapp_media_picture_bitmap(const struct eapp_media_picture *picture)
{
    return (const struct eapp_bitmap *)picture;
}

void eapp_media_picture_free(struct eapp_media_picture *picture)
{
    assert(picture);
    open_pictures--;
}

void eapp_fill_rect(const struct eapp_framebuffer *fb, int x, int y, int width,
                    int height, uint16_t color)
{
    for (int j = y; j < y + height; j++)
        for (int i = x; i < x + width; i++)
            if (i >= 0 && j >= 0 && i < (int)fb->width && j < (int)fb->height)
                fb->pixels[(unsigned)j * fb->stride_pixels + (unsigned)i] = color;
}

void eapp_clear(const struct eapp_framebuffer *fb, uint16_t color)
{
    eapp_fill_rect(fb, 0, 0, (int)fb->width, (int)fb->height, color);
}

/* ---- words ------------------------------------------------------------------ */

static void test_words(void)
{
    locale = "de_DE";
    words_start();
    assert(!strcmp(word(WORD_YES), "Ja"));
    assert(!strcmp(words_translate(NULL, "Cancel"), "Abbrechen"));
    assert(!words_translate(NULL, "Something else"));
    locale = "de_CH";
    words_start();
    assert(!strcmp(word(WORD_YES), "Ja"));
    static const char *const others[] = {"en_US", "ja_JP", "d", "deu_DE", "", NULL};
    for (unsigned i = 0; i < sizeof others / sizeof others[0]; i++) {
        locale = others[i];
        words_start();
        assert(!strcmp(word(WORD_YES), "Yes"));
        assert(!words_translate(NULL, "Yes"));
    }
}

/* ---- letters ---------------------------------------------------------------- */

static struct eapp_framebuffer screen(void)
{
    const size_t bytes = 320 * 240 * sizeof(uint16_t);
    struct eapp_framebuffer fb = {
        .pixels = malloc(bytes), .width = 320, .height = 240, .stride_pixels = 320};
    memset(fb.pixels, 0, bytes);
    return fb;
}

static int lit(const struct eapp_framebuffer *fb, int x, int y, int width, int height)
{
    int count = 0;
    for (int j = y; j < y + height; j++)
        for (int i = x; i < x + width; i++)
            count += fb->pixels[(unsigned)j * fb->stride_pixels + (unsigned)i] != 0;
    return count;
}

static void test_letters(void)
{
    struct eapp_framebuffer fb = screen();
    const char *stray = "a\xff\xe2\x82"; /* cut inside a character */
    assert(width_of("A", 1, 2) == 2 * width_of("A", 1, 1));
    assert(width_of("\u00c4", 2, 1) == width_of("A", 1, 1));
    assert(width_of(stray, strlen(stray), 1) > 0);
    letters_draw(&fb, 0, 0, 320, stray, 0xffff, 2, EAPP_ALIGN_LEFT);
    eapp_clear(&fb, 0);

    letters_draw(&fb, 100, 20, 40, "A long text in a small place", 0xffff, 2,
                 EAPP_ALIGN_LEFT);
    assert(lit(&fb, 100, 20, 40, 24) &&
           lit(&fb, 0, 0, 320, 240) == lit(&fb, 100, 20, 40, 24));
    eapp_clear(&fb, 0);
    letters_draw(&fb, 0, 0, 320, "A", 0xffff, 1, EAPP_ALIGN_RIGHT);
    assert(!lit(&fb, 0, 0, 310, 240) && lit(&fb, 310, 0, 10, 12));

    const char *next, *text = "one two\nthree";
    const int width = width_of("one tw", 6, 1);
    assert(line_of(text, width, 1, &next) == 3 && !strncmp(next, "two", 3));
    assert(line_of(next, width, 1, &next) == 3 && !strcmp(next, "three"));
    assert(line_of(next, 100, 1, &next) == 5 && !next);
    assert(line_of("", 100, 1, &next) == 0 && !next);
    assert(letters_draw_wrapped(NULL, 0, 0, 100, "", 0, 1) == 0);
    assert(letters_draw_wrapped(NULL, 0, 0, 100, "a\n", 0, 1) == 1);
    assert(letters_draw_wrapped(NULL, 0, 0, 100, "a\n\nb", 0, 1) == 3);
    /* a word longer than the line, and a line narrower than a letter */
    assert(letters_draw_wrapped(NULL, 0, 0, width_of("aaa", 3, 1), "aaaaaaa", 0, 1) ==
           3);
    assert(letters_draw_wrapped(NULL, 0, 0, 1, "abc", 0, 1) == 3);
    free(fb.pixels);
}

static void test_screens(void)
{
    struct eapp_framebuffer fb = screen();
    struct eapp_menu_item items[40];
    for (int i = 0; i < 40; i++)
        items[i] = (struct eapp_menu_item){
            "A label far too long to leave room for its value", i % 2 ? "Value" : NULL};
    struct eapp_menu menu = {.title = "Title", .items = items, .count = 40, .scale = 2};
    for (menu.selected = 0; menu.selected < 39; menu.selected++) {
        menu_draw(&menu, &fb);
        assert(menu.first <= menu.selected && menu.selected < menu.first + 9);
    }
    menu.selected = 0;
    menu_draw(&menu, &fb);
    assert(menu.first == 0);

    struct eapp_page_block blocks[12];
    for (int i = 0; i < 12; i++)
        blocks[i] = (struct eapp_page_block){"Two lines of\ntext", i % 2};
    struct eapp_page page = {.blocks = blocks, .count = 12, .scale = 2, .offset = 1000};
    page_draw(&page, &fb);
    assert(page.lines == 35 && page.offset == (int)(page.lines - page.shown));
    page = (struct eapp_page){.blocks = blocks, .count = 1, .scale = 2, .offset = 3};
    page_draw(&page, &fb);
    assert(page.offset == 0 && lit(&fb, 0, 8, 320, 44));

    const struct eapp_table_column columns[] = {{"", 8, 20, EAPP_ALIGN_LEFT},
                                                {"Score", 32, 100, EAPP_ALIGN_RIGHT}};
    const char *cells[2 * 30];
    for (int i = 0; i < 60; i++)
        cells[i] = "12";
    struct eapp_table table = {.title = "Scores",
                               .columns = columns,
                               .column_count = 2,
                               .cells = cells,
                               .rows = 30,
                               .highlighted = 1,
                               .scale = 1};
    table_draw(&table, &fb);
    table.rows = 0;
    table_draw(&table, &fb);
    free(fb.pixels);
}

/* ---- colours ---------------------------------------------------------------- */

static uint16_t pixels[64 * 64];

static int colours_of(uint16_t a, uint16_t b, uint32_t out[3])
{
    for (int i = 0; i < 64 * 64; i++)
        pixels[i] = i % 4 ? a : b;
    cover = (struct eapp_bitmap){pixels, 64, 64, 64, -1};
    key++;
    return music_colours(NULL, out);
}

static void test_colours(void)
{
    uint32_t out[3] = {1, 2, 3};
    track = 5;
    state = EAPP_MUSIC_STOPPED;
    assert(!colours_of(0xf800, 0xf800, out) && !reads);
    state = EAPP_MUSIC_PLAYING;
    assert(!colours_of(0x8410, 0x4208, out)); /* greys */
    assert(out[0] == 1 && out[1] == 2 && out[2] == 3);

    assert(colours_of(0xf800, 0x0000, out)); /* red with black */
    assert(out[2] == 0xff0000 && out[1] == 0xffffff);
    assert(out[0] >> 16 && !(out[0] & 0xffff));
    assert(colours_of(0xffe0, 0xffff, out)); /* yellow with white */
    const int red = out[0] >> 16, green = out[0] >> 8 & 255, blue = out[0] & 255;
    assert(color_luma(red, green, blue) <= PAPER_LUMA);

    const int before = reads;
    assert(music_colours(NULL, out) && reads == before); /* once for a track */
    cover.width = 0; /* a picture that fails to load */
    key++;
    assert(!music_colours(NULL, out) && reads == before + 1);
    cover.pixels = NULL;
    key++;
    assert(!music_colours(NULL, out));
    track = 0;
    key++;
    assert(!music_colours(NULL, out) && reads == before + 2);
    assert(!open_images && !open_pictures);
}

int main(void)
{
    test_words();
    test_letters();
    test_screens();
    test_colours();
    return 0;
}
