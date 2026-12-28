/* SPDX-License-Identifier: GPL-3.0-only */

#include "card.h"
#include "geometry.h"
#include "paint.h"
#include "scale.h"
#include "shared.h"
#include "osos-2.0.5.h"
#include "rv_canvas.h"
#include "rv_libc.h"
#include "rv_media.h"
#include <stddef.h>

enum {
    DURATION_US = 180000,
    /* A frame slower than this moves the card by this much, so a slow one
     * skips little of the movement. */
    LONGEST_STEP_US = 70000,
    FIRST_STEP_US = 33000,
    INSET = 12,
    TIME_WIDTH = 44,
    TIME_GAP = 6,
    MARK_WIDTH = 18,
    MARK_GAP = 4,
    SCROLLBAR_WIDTH = 6,
    STRIPE = 10,    /* the text colour's part of 255 in every second row */
    ROW_TEXT_Y = 1, /* the capitals then stand in the row's middle */
    TITLE_Y = 4,    /* the header's two lines, as Cover Flow places them */
    TITLE_ROWS = 22,
    ARTIST_Y = 25,
    ARTIST_ROWS = 14,
    TITLE_BYTES = 96,
    LONG_TITLE_BYTES = 256, /* the scrolling title, as in the grid's caption */
};

/* What a visible row shows, read when it first draws. */
struct track {
    int index; /* -1: not read */
    uint8_t playing;
    int width; /* of the whole title when it is too long, else 0 */
    int time_width;
    char title[TITLE_BYTES], time[12]; /* the title cut to its room */
};

static struct {
    rv_extension_handle self;
    void *model; /* the grid's; it outlives the card */
    /* The album's cover for the movement; without it the card opens and closes
     * at once. */
    uint8_t *cover;
    /* The finished card in RGB565 while it moves, which the art fades to.
     * Without it the art stays until the movement ends. */
    uint16_t *page;
    struct rv_timer *marquee_timer, *scrollbar_timer;
    uint32_t scrollbar_ms; /* since the list scrolled or opened */
    uint8_t scrollbar_alpha;
    int marquee_offset, marquee_hold;
    uint8_t shown, fitted, covered;
    uint8_t pressed;  /* Select went down on the card at rest */
    int8_t direction; /* 1 opening, -1 closing, 0 at rest */
    int album, tracks, selected, first;
    int progress;
    uint32_t elapsed_us, last_us;
    int x, y, width, height; /* the lifted cover's place and the canvas */
    char title[TITLE_BYTES], artist[TITLE_BYTES];
    int long_index; /* the track of `long_title`, -1 for none */
    char long_title[LONG_TITLE_BYTES];
    struct track rows[CARD_ROWS];
} card;

int card_shown(void)
{
    return card.shown;
}

int card_album(void)
{
    return card.album;
}

int card_track(void)
{
    return card.selected;
}

static struct card_box box(void)
{
    return card_box(card.progress, card.x, card.y, card.width, card.height);
}

static void invalidate(int x, int y, int width, int height)
{
    /* The edge around the card runs past the bottom of the screen. */
    if (height > card.height - y)
        height = card.height - y;
    struct rv_rect rect = {(int16_t)x, (int16_t)y, (int16_t)width, (int16_t)height};
    rv_ui_invalidate(card.self, &rect);
}

static void stop_marquee(void)
{
    rv_timer_stop(card.self, &card.marquee_timer);
    card.marquee_offset = 0;
    card.marquee_hold = MARQUEE_HOLD_TICKS;
}

static void stop_scrollbar(void)
{
    rv_timer_stop(card.self, &card.scrollbar_timer);
    card.scrollbar_ms = SCROLLBAR_HOLD_MS + SCROLLBAR_FADE_MS;
}

static void scrollbar_tick(void *arg)
{
    (void)arg;
    card.scrollbar_ms += SCROLLBAR_TICK_MS;
    uint32_t alpha = scrollbar_alpha(card.scrollbar_ms);
    if (alpha == card.scrollbar_alpha)
        return;
    struct card_box b = box();
    int width = scrollbar_width();
    invalidate(b.x + b.width - width, b.y + CARD_HEADER, width, CARD_ROWS * CARD_ROW);
    if (!alpha)
        stop_scrollbar();
}

/* It also shows once the card is open, to tell that more tracks follow. */
static void show_scrollbar(void)
{
    card.scrollbar_ms = 0;
    if (card.tracks > CARD_ROWS && !card.scrollbar_timer)
        card.scrollbar_timer =
            rv_timer_repeat(card.self, SCROLLBAR_TICK_MS, scrollbar_tick, NULL);
}

/* The grid's dimming. */

uint32_t card_keep(void)
{
    return 256 -
           (card.shown ? (uint32_t)(CARD_DIM * card_grown(card.progress)) >> 8 : 0);
}

int card_slid(int distance)
{
    return card.shown ? distance * card_grown(card.progress) >> 8 : 0;
}

rv_color card_dimmed(rv_color color)
{
    return rv_gfx_mix(color, 0, (uint8_t)(256 - card_keep()));
}

/* The tracks. */

static void forget_rows(void)
{
    for (int i = 0; i < CARD_ROWS; i++)
        card.rows[i].index = -1;
    card.long_index = -1;
}

static int now_playing(int index)
{
    uint8_t playing = 0;
    void *browser = grid_browser(card.model);
    if (browser)
        MediaBrowser_IsSongNowPlaying(browser, index, &playing);
    return playing != 0;
}

/* Cuts `text` to `width` with three dots; only during a draw. */
static void fit(char *text, uint8_t font, int width)
{
    if (rv_gfx_measure(font, text) <= width)
        return;
    int length = (int)strlen(text);
    while (length > 0) {
        do
            length--;
        while (length > 0 && ((uint8_t)text[length] & 0xc0) == 0x80);
        while (length > 0 && text[length - 1] == ' ')
            length--;
        if (length > TITLE_BYTES - 4)
            continue;
        memcpy(text + length, "...", 4);
        if (rv_gfx_measure(font, text) <= width)
            return;
    }
}

static int title_width(const struct track *row)
{
    return CARD_WIDTH - 2 * INSET - row->time_width -
           (row->playing ? MARK_WIDTH + MARK_GAP : 0) -
           (card.tracks > CARD_ROWS ? SCROLLBAR_WIDTH : 0);
}

/* The track's whole title into card.long_title, its length into `time` unless
 * that is NULL. */
static void read_track(int index, char *time, uint32_t time_bytes)
{
    uint32_t item[MediaItem_bytes / 4], text[NativeString_bytes / 4];
    struct NativeString *string = (struct NativeString *)text;
    card.long_index = index;
    card.long_title[0] = 0;
    rv_media_model_item(card.model, index, rv_media_item(item));
    if (rv_media_item_valid(item)) {
        const char *title = rv_media_item_text(item, MediaItem_title_method, string);
        rv_copy_utf8(card.long_title, sizeof card.long_title, title);
        NativeString_Destroy(string);
        if (time)
            rv_format_duration(time, time_bytes,
                               MediaItem_GetDurationMs(rv_media_item(item)) / 1000);
    }
    MediaItem_Destroy(rv_media_item(item));
}

static struct track *track(int index)
{
    struct track *row = &card.rows[index % CARD_ROWS];
    if (row->index == index)
        return row;
    row->index = index;
    row->playing = (uint8_t)now_playing(index);
    row->time[0] = 0;
    read_track(index, row->time, sizeof row->time);
    int time = rv_gfx_measure(RV_FONT_TITLE, row->time) + TIME_GAP;
    row->time_width = time > TIME_WIDTH ? time : TIME_WIDTH;
    int width = rv_gfx_measure(RV_FONT_TITLE, card.long_title), room = title_width(row);
    row->width = width > room ? width : 0;
    rv_copy_utf8(row->title, sizeof row->title, card.long_title);
    fit(row->title, RV_FONT_TITLE, room);
    return row;
}

static void read_header(void)
{
    uint32_t text[NativeString_bytes / 4];
    struct NativeString *string = (struct NativeString *)text;
    NativeString_InitEmpty(string);
    grid_album_name(grid_browser(card.model), card.album, string);
    rv_copy_utf8(card.title, sizeof card.title, NativeString_GetUtf8(string));
    NativeString_Destroy(string);
    NativeString_InitEmpty(string);
    LibraryBrowser_CopyAlbumArtistSubtitle(card.model, card.album, string);
    const char *artist = NativeString_GetUtf8(string);
    rv_copy_utf8(card.artist, sizeof card.artist, artist);
    NativeString_Destroy(string);
    card.fitted = 0;
}

/* The animation. */

static void free_page(void)
{
    if (card.page)
        rv_free(card.self, card.page);
    card.page = NULL;
}

static void finish(void)
{
    card.direction = 0;
    free_page();
    if (!card.progress)
        card_release();
    else
        show_scrollbar();
    rv_ui_invalidate(card.self, NULL);
}

/* Moves the card on at the end of each draw and asks for the next frame. */
static void step(void)
{
    uint32_t now = Clock_GetMicroseconds(), delta = now - card.last_us;
    card.last_us = now;
    if (delta > LONGEST_STEP_US)
        delta = LONGEST_STEP_US;
    if (card.direction > 0)
        card.elapsed_us = card.elapsed_us + delta < DURATION_US
                              ? card.elapsed_us + delta
                              : DURATION_US;
    else
        card.elapsed_us = card.elapsed_us > delta ? card.elapsed_us - delta : 0;
    struct card_box before = box();
    uint32_t keep = card_keep();
    card.progress = (int)(card.elapsed_us / 16 * CARD_DONE / (DURATION_US / 16));
    if (card.progress == (card.direction > 0 ? CARD_DONE : 0)) {
        finish();
        return;
    }
    if (card_keep() != keep) {
        invalidate(0, 0, card.width, card.height);
    } else {
        struct card_box b = card_union(before, box());
        invalidate(b.x - GRID_EDGE, b.y - GRID_EDGE, b.width + 2 * GRID_EDGE,
                   b.height + 2 * GRID_EDGE);
    }
}

static void start(int direction)
{
    card.direction = (int8_t)direction;
    stop_marquee();
    rv_timer_stop(card.self, &card.scrollbar_timer);
    if (direction > 0)
        card.scrollbar_ms = 0;
    if (!card.cover) {
        card.progress = direction > 0 ? CARD_DONE : 0;
        card.elapsed_us = direction > 0 ? DURATION_US : 0;
        finish();
        return;
    }
    /* The first frame already moves. */
    card.last_us = Clock_GetMicroseconds() - FIRST_STEP_US;
    rv_ui_invalidate(card.self, NULL);
    step();
}

void card_open(rv_extension_handle self, void *model, int album, int x, int y,
               int width, int height)
{
    memset(&card, 0, sizeof card);
    card.self = self;
    card.model = model;
    card.album = album;
    card.x = x;
    card.y = y;
    card.width = width;
    card.height = height;
    card.tracks = (int)MediaBrowser_CountSongs(grid_browser(model));
    if (card.tracks <= 0)
        return;
    forget_rows();
    read_header();
    card.shown = 1;
    card.cover = rv_alloc(self, SCALE_SOURCE * SCALE_SOURCE * 2);
    if (card.cover && !grid_copy_cover(album, card.cover, 1)) {
        rv_free(self, card.cover);
        card.cover = NULL;
    }
    start(1);
}

void card_release(void)
{
    stop_marquee();
    stop_scrollbar();
    free_page();
    if (card.cover)
        rv_free(card.self, card.cover);
    card.cover = NULL;
    card.shown = 0;
    card.direction = 0;
    card.progress = 0;
}

/* The movement ends at once under another screen. */
void card_covered(void)
{
    card.covered = 1;
    stop_marquee();
    stop_scrollbar();
    if (!card.shown || !card.direction)
        return;
    int closing = card.direction < 0;
    card.direction = 0;
    free_page();
    card.progress = CARD_DONE;
    card.elapsed_us = DURATION_US;
    if (closing)
        card_release();
}

/* Another screen may have selected another album on the shared browser, or the
 * library may have lost this one. */
void card_uncovered(void)
{
    card.covered = 0;
    if (!card.shown)
        return;
    void *browser = grid_browser(card.model);
    if (!browser || card.album >= grid_album_count(card.model) ||
        MediaBrowser_SelectAlbumIndex(browser, card.album) ||
        (card.tracks = (int)MediaBrowser_CountSongs(browser)) <= 0) {
        card_release();
        return;
    }
    card.selected = grid_clamp(card.selected, 0, card.tracks - 1);
    card.first = card_first_row(
        grid_clamp(card.first, 0,
                   card.tracks > CARD_ROWS ? card.tracks - CARD_ROWS : 0),
        card.selected);
    forget_rows();
    read_header();
}

/* Drawing. */

/* The lifted cover's edge thins away while the art fades. */
static int edge(void)
{
    return GRID_EDGE - GRID_EDGE * card_fade(card.progress) / CARD_WEIGHT;
}

int card_hides(int x, int y, int width, int height)
{
    if (!card.shown)
        return 0;
    struct card_box b = box();
    int e = edge();
    return x >= b.x - e && y >= b.y - e && x + width <= b.x + b.width + e &&
           y + height <= b.y + b.height + e;
}

static int part(struct rv_rect *out, int x0, int y0, int x1, int y1)
{
    if (x1 <= x0 || y1 <= y0)
        return 0;
    *out = (struct rv_rect){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0),
                            (int16_t)(y1 - y0)};
    return 1;
}

int card_around(const struct rv_rect *clip, struct rv_rect *parts)
{
    int x0 = clip->x, y0 = clip->y, x1 = x0 + clip->width, y1 = y0 + clip->height;
    if (!card.shown)
        return part(parts, x0, y0, x1, y1);
    struct card_box b = box();
    int e = edge();
    int left = grid_clamp(b.x - e, x0, x1),
        right = grid_clamp(b.x + b.width + e, x0, x1);
    int top = grid_clamp(b.y - e, y0, y1),
        bottom = grid_clamp(b.y + b.height + e, y0, y1);
    int count = part(parts, x0, y0, x1, top);
    count += part(parts + count, x0, bottom, x1, y1);
    count += part(parts + count, x0, top, left, bottom);
    return count + part(parts + count, right, top, x1, bottom);
}

/* The list keeps its place below the card's top and its middle column while the
 * card still grows. */
static void draw_art(const struct rv_rect *clip, const struct card_box *b)
{
    uint32_t weight = card.page ? (uint32_t)card_fade(card.progress) : 0;
    const uint16_t *page = card.page ? card.page + (CARD_WIDTH - b->width) / 2 : NULL;
    int most = STRIP_PIXELS / b->width;
    struct zoom zoom;
    zoom_init(&zoom, b->width, b->height);
    for (int first = 0; first < b->height; first += most) {
        int rows = b->height - first < most ? b->height - first : most;
        if (!meets(clip, b->x, b->y + first, b->width, rows))
            continue;
        uint32_t *pixels = strip(b->width, rows);
        for (int row = 0; row < rows; row++)
            zoom_row(pixels + row * b->width, &zoom, card.cover, SCALE_SOURCE * 2,
                     first + row, b->width,
                     page ? page + (first + row) * CARD_WIDTH : NULL, weight);
        strip_draw(b->x, b->y + first, rows);
    }
}

static void text(int x, int y, int width, int height, uint8_t font, rv_color color,
                 const char *utf8, int8_t align)
{
    struct rv_rect rect = {(int16_t)x, (int16_t)y, (int16_t)width, (int16_t)height};
    if (*utf8)
        rv_gfx_text_in(&rect, font, color, utf8, align);
}

/* Stock's mark of the playing song, in the look of the text beside it. */
static void draw_mark(int x, int y, rv_color ink)
{
    int light = (int)((ink >> 16 & 0xff) + (ink >> 8 & 0xff) + (ink & 0xff)) > 382;
    const uint8_t *icon =
        stock_bitmap(light ? RES_Media_NowPlayingIcon_Playlist_White_Image
                           : RES_Media_NowPlayingIcon_Playlist_Black_Image);
    if (icon)
        rv_gfx_bmap_rows(x + (MARK_WIDTH - bmap_width(icon)) / 2,
                         y + (CARD_ROW - bmap_height(icon)) / 2, icon,
                         bmap_height(icon), ink);
}

/* The clip lies inside the rectangle, so a text may run past its ends. */
static int within(const struct rv_rect *clip, int x, int y, int width, int height)
{
    return clip->x >= x && clip->y >= y && clip->x + clip->width <= x + width &&
           clip->y + clip->height <= y + height;
}

static void marquee_tick(void *arg)
{
    (void)arg;
    const struct track *row = &card.rows[card.selected % CARD_ROWS];
    if (card.marquee_hold) {
        card.marquee_hold--;
        return;
    }
    /* A redraw of both at once would reach past the title and start it over. */
    if (card.scrollbar_timer)
        return;
    if (++card.marquee_offset >= row->width + MARQUEE_GAP)
        stop_marquee();
    struct card_box b = box();
    invalidate(b.x + INSET,
               b.y + CARD_HEADER + (card.selected - card.first) * CARD_ROW + ROW_TEXT_Y,
               title_width(row), CARD_ROW - ROW_TEXT_Y);
}

/* A title that is too long ends in dots. The selected one scrolls: a tick
 * redraws the title's place alone, which cuts the moving text to it. Any other
 * redraw starts it over. */
static void draw_title(const struct rv_rect *clip, const struct track *row, int x,
                       int y, rv_color color, int scrolls)
{
    int width = title_width(row);
    if (!meets(clip, x, y, width, CARD_ROW))
        return;
    if (!scrolls || !row->width) {
        text(x, y, width, CARD_ROW, RV_FONT_TITLE, color, row->title, RV_ALIGN_LEFT);
        return;
    }
    if (!within(clip, x, y, width, CARD_ROW))
        stop_marquee();
    if (card.marquee_offset) {
        int at = x - card.marquee_offset;
        if (card.long_index != row->index)
            read_track(row->index, NULL, 0);
        text(at, y, width, CARD_ROW, RV_FONT_TITLE, color, card.long_title,
             RV_ALIGN_LEFT);
        text(at + row->width + MARQUEE_GAP, y, width, CARD_ROW, RV_FONT_TITLE, color,
             card.long_title, RV_ALIGN_LEFT);
    } else {
        text(x, y, width, CARD_ROW, RV_FONT_TITLE, color, row->title, RV_ALIGN_LEFT);
    }
    if (!card.marquee_timer && !card.covered && !card.direction)
        card.marquee_timer =
            rv_timer_repeat(card.self, MARQUEE_TICK_MS, marquee_tick, NULL);
}

static rv_color row_color(int index, rv_color background)
{
    return index & 1 ? background
                     : rv_gfx_mix(background, rv_gfx_color(RV_COLOR_ROLE_TEXT), STRIPE);
}

static void draw_row(const struct rv_rect *clip, int index, int x, int y,
                     rv_color background)
{
    if (index >= card.tracks) {
        fill(x, y, CARD_WIDTH, CARD_ROW, background);
        return;
    }
    const struct track *row = track(index);
    int selected = index == card.selected;
    if (selected) {
        struct rv_rect bar = {(int16_t)x, (int16_t)y, CARD_WIDTH, CARD_ROW};
        rv_gfx_bar(&bar, 0);
    } else {
        fill(x, y, CARD_WIDTH, CARD_ROW, row_color(index, background));
    }
    rv_color color =
        rv_gfx_color(selected ? RV_COLOR_ROLE_HIGHLIGHT_TEXT : RV_COLOR_ROLE_TEXT);
    int right =
        x + CARD_WIDTH - INSET - (card.tracks > CARD_ROWS ? SCROLLBAR_WIDTH : 0);
    draw_title(clip, row, x + INSET, y + ROW_TEXT_Y, color, selected);
    text(right - row->time_width, y + ROW_TEXT_Y, row->time_width, CARD_ROW,
         RV_FONT_TITLE, color, row->time, RV_ALIGN_RIGHT);
    if (row->playing)
        draw_mark(right - row->time_width - MARK_WIDTH, y, color);
}

/* Cover Flow's header: its picture with the album and the artist on it. */
static void draw_header(int x, int y, rv_color background)
{
    if (!card.fitted) {
        fit(card.title, RV_FONT_LARGE, CARD_WIDTH - 2 * INSET);
        fit(card.artist, RV_FONT_TEXT, CARD_WIDTH - 2 * INSET);
        card.fitted = 1;
    }
    const uint8_t *art = stock_bitmap(RES_CoverFlow_Backside_Top_Image);
    if (!art || bmap_height(art) < CARD_HEADER)
        fill(x, y, CARD_WIDTH, CARD_HEADER, background);
    if (art)
        rv_gfx_bmap_tile(x, y, CARD_WIDTH, art);
    rv_color color = rv_gfx_stock_text(0xffffffffu);
    text(x + INSET, y + (*card.artist ? TITLE_Y : (CARD_HEADER - TITLE_ROWS) / 2),
         CARD_WIDTH - 2 * INSET, TITLE_ROWS, RV_FONT_LARGE, color, card.title,
         RV_ALIGN_LEFT);
    text(x + INSET, y + ARTIST_Y, CARD_WIDTH - 2 * INSET, ARTIST_ROWS, RV_FONT_TEXT,
         color, card.artist, RV_ALIGN_LEFT);
}

static void draw_tracks(const struct rv_rect *clip, int x, int y, rv_color background)
{
    if (meets(clip, x, y, CARD_WIDTH, CARD_HEADER))
        draw_header(x, y, background);
    int top = y + CARD_HEADER;
    for (int i = 0; i < CARD_ROWS; i++)
        if (meets(clip, x, top + i * CARD_ROW, CARD_WIDTH, CARD_ROW))
            draw_row(clip, card.first + i, x, top + i * CARD_ROW, background);
    int y0, y1;
    card.scrollbar_alpha = (uint8_t)scrollbar_alpha(card.scrollbar_ms);
    if (card.scrollbar_alpha &&
        card_scrollbar_span(card.tracks, card.first, scrollbar_caps(), &y0, &y1))
        scrollbar_thumb(clip, x + CARD_WIDTH, top + y0, top + y1, card.scrollbar_alpha);
}

/* The finished card is painted at its place in the movement's first frame and
 * read back; the frame's own picture covers it before anyone sees it. */
void card_prepare(const struct rv_rect *clip)
{
    if (!card.shown || !card.direction || card.page)
        return;
    struct card_box b = card_box(CARD_DONE, card.x, card.y, card.width, card.height);
    if (clip->width < card.width || clip->height < card.height ||
        !(card.page =
              rv_alloc(card.self, CARD_WIDTH * CARD_HEIGHT * sizeof *card.page)))
        return;
    struct rv_rect rect = {(int16_t)b.x, (int16_t)b.y, CARD_WIDTH, CARD_HEIGHT};
    rv_color background = rv_gfx_color(RV_COLOR_ROLE_BACKGROUND);
    draw_tracks(clip, b.x, b.y, background);
    if (rv_gfx_read(&rect, card.page) != RV_OK)
        free_page();
    fill(b.x, b.y, CARD_WIDTH, CARD_HEIGHT, card_dimmed(background));
}

static void draw_card(const struct rv_rect *clip)
{
    struct card_box b = box();
    int e = edge();
    if (!meets(clip, b.x - e, b.y - e, b.width + 2 * e, b.height + 2 * e))
        return;
    if (e)
        frame(b.x - e, b.y - e, b.width + 2 * e, b.height + 2 * e, e,
              rv_gfx_color(RV_COLOR_ROLE_HIGHLIGHT));
    if (card.direction)
        draw_art(clip, &b);
    else
        draw_tracks(clip, b.x, b.y, rv_gfx_color(RV_COLOR_ROLE_BACKGROUND));
}

void card_draw(const struct rv_rect *clip)
{
    if (!card.shown)
        return;
    draw_card(clip);
    if (card.direction)
        step();
}

/* Input. */

static void invalidate_row(int index)
{
    struct card_box b = box();
    invalidate(b.x, b.y + CARD_HEADER + (index - card.first) * CARD_ROW, CARD_WIDTH,
               CARD_ROW);
}

enum card_result card_input(const struct rv_input *in)
{
    int button = in->kind != RV_INPUT_KIND_WHEEL && in->kind != RV_INPUT_KIND_HOLD;
    int center = in->button == RV_BUTTON_CENTER, menu = in->button == RV_BUTTON_MENU;
    if (button && !center && !menu)
        return CARD_IGNORED;
    if (in->kind == RV_INPUT_KIND_PRESS && menu) {
        /* Turns an opening card around, and lets a closing one go on. */
        if (card.direction >= 0) {
            /* The cover may have loaded since the card opened. */
            if (card.cover)
                grid_copy_cover(card.album, card.cover, 0);
            start(-1);
        }
        return CARD_CONSUMED;
    }
    if (center && in->kind == RV_INPUT_KIND_PRESS)
        card.pressed = !card.direction;
    if (card.direction)
        return CARD_CONSUMED;
    if (in->kind == RV_INPUT_KIND_WHEEL) {
        int next = rv_canvas_step(card.selected, in->delta, card.tracks - 1);
        if (next == card.selected)
            return CARD_CONSUMED;
        stop_marquee();
        int previous = card.selected, first = card_first_row(card.first, next);
        card.selected = next;
        if (first != card.first) {
            card.first = first;
            show_scrollbar();
            struct card_box b = box();
            invalidate(b.x, b.y + CARD_HEADER, CARD_WIDTH, CARD_ROWS * CARD_ROW);
        } else {
            invalidate_row(previous);
            invalidate_row(next);
        }
        return CARD_CONSUMED;
    }
    if (center && card.pressed &&
        (in->kind == RV_INPUT_KIND_RELEASE || in->kind == RV_INPUT_KIND_LONG_PRESS)) {
        card.pressed = 0; /* one press plays or opens the menu */
        return in->kind == RV_INPUT_KIND_RELEASE ? CARD_PLAY : CARD_MENU;
    }
    return CARD_CONSUMED;
}

void card_tick(void)
{
    if (!card.shown || card.direction || card.covered)
        return;
    for (int i = 0; i < CARD_ROWS; i++) {
        struct track *row = &card.rows[i];
        if (row->index < card.first || row->index >= card.first + CARD_ROWS)
            continue;
        uint8_t playing = (uint8_t)now_playing(row->index);
        if (playing != row->playing) {
            int index = row->index;
            row->index = -1; /* the mark changes the title's room */
            invalidate_row(index);
        }
    }
}
