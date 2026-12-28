/* SPDX-License-Identifier: GPL-3.0-only */

/* The screens over a paused cart: the pause menu, its settings, the music
 * controls, the help and the scores. */

#include <string.h>

#include "eapp_draw.h"
#include "eapp_ui.h"
#include "games/arcade/vm.h"
#include "shell.h"

#define SCALE 2
#define CART_ITEMS 5 /* menuitem() of a cart takes 1 to 5 */

#define LIFTED_MS 150 /* the touch can go for a frame as the finger turns */

/* The rows a list moves by this frame's turn of the wheel, as PodBox's lists
 * count them. Clicks short of a row are dropped when the finger is off and the
 * last row was LIFTED_MS ago. */
static int32_t wheel_rows(struct arcade_scroll *scroll)
{
    if (!frame->wheel.touched && scroll->quiet >= LIFTED_MS)
        scroll->carry = 0;
    const uint32_t ms = frame->delta_ms ? frame->delta_ms : 1;
    return arcade_scroll(scroll, take_wheel(), ms < 1000 ? 1000 / ms : 1);
}

/* `at` moved by `rows` among `count`. The first row of a turn goes from one
 * end to the other, as in PodBox. arcade_scroll leaves no speed after it. */
static int64_t scrolled(const struct arcade_scroll *scroll, int64_t at, int32_t rows,
                        int64_t count)
{
    const int first = !scroll->vel;
    at += rows;
    if (at >= count)
        return first ? 0 : count - 1;
    if (at < 0)
        return first ? count - 1 : 0;
    return at;
}

/* Shows a list until a row is chosen; -1 when backed out of or the app ends. */
static int choose(const char *title, const struct eapp_menu_item *items, unsigned count,
                  unsigned selected)
{
    struct eapp_menu menu = {
        .title = title, .items = items, .count = count, .selected = selected, .scale = SCALE};
    struct arcade_scroll scroll = {0};
    struct eapp_input_event event;
    while (!leaving) {
        while (next_event(&event)) {
            enum eapp_menu_action action = eapp_menu_input(&menu, &event);
            if (action == EAPP_MENU_SELECT)
                return menu.selected;
            if (action == EAPP_MENU_BACK)
                return -1;
        }
        menu.selected = (unsigned)scrolled(&scroll, menu.selected, wheel_rows(&scroll), count);
        menu_draw(&menu, &frame->framebuffer);
        wait_frame();
    }
    return -1;
}

static const char *option_value(const struct arcade_option *option, char *out, unsigned capacity)
{
    if (option->type == ARCADE_OPT_ONOFF)
        return option->value ? word(WORD_ON) : word(WORD_OFF);
    if (option->type == ARCADE_OPT_CHOICE)
        return option->choice[option->value];
    eapp_format(out, capacity, "%d", (int)option->value);
    return out;
}

/* Turns a number with the wheel; Menu leaves it as it was. */
static int32_t choose_number(const struct arcade_option *option)
{
    char text[16];
    struct arcade_scroll scroll = {0};
    struct eapp_input_event event;
    const int64_t values = ((int64_t)option->max - option->min) / option->step + 1;
    const int64_t last = option->min + (values - 1) * option->step;
    int64_t value = option->value;
    for (;;) {
        const int32_t rows = wheel_rows(&scroll);
        int64_t moved = 0;
        if (rows)
            value = option->min + option->step * scrolled(&scroll,
                                                          (value - option->min) / option->step,
                                                          rows, values);
        while (next_event(&event)) {
            if (event.type != EAPP_INPUT_PRESS)
                continue;
            if (event.button == EAPP_BUTTON_CENTER)
                return (int32_t)value;
            if (event.button == EAPP_BUTTON_MENU)
                return option->value;
            moved += (event.button == EAPP_BUTTON_NEXT) - (event.button == EAPP_BUTTON_PREVIOUS);
        }
        value += moved * option->step;
        value = value < option->min ? option->min : value > last ? last : value;
        eapp_format(text, sizeof text, "%d", (int)value);
        struct eapp_menu_item item = {option->title, text};
        struct eapp_menu menu = {
            .title = word(WORD_SETTINGS), .items = &item, .count = 1, .scale = SCALE};
        menu_draw(&menu, &frame->framebuffer);
        wait_frame();
    }
}

static void edit_option(int i)
{
    const struct arcade_option *option = &arcade_options(vm)->o[i];
    int32_t value = option->value;
    if (option->type == ARCADE_OPT_ONOFF) {
        value = !value;
    } else if (option->type == ARCADE_OPT_CHOICE) {
        struct eapp_menu_item items[ARCADE_CHOICES];
        for (int k = 0; k < option->nchoices; k++)
            items[k] = (struct eapp_menu_item){option->choice[k], k == value ? "*" : NULL};
        int chosen = choose(option->title, items, option->nchoices, value);
        value = chosen < 0 ? value : chosen;
    } else {
        value = choose_number(option);
    }
    if (value != option->value) {
        arcade_option_set(vm, i, value);
        store_options_changed();
    }
}

static void settings_menu(void)
{
    static char values[ARCADE_OPTIONS][16];
    struct eapp_menu_item items[ARCADE_OPTIONS + 1];
    int at = 0;
    while (at >= 0) {
        const struct arcade_options *options = arcade_options(vm);
        int count = options->count;
        for (int i = 0; i < count; i++)
            items[i] = (struct eapp_menu_item){
                options->o[i].title, option_value(&options->o[i], values[i], sizeof values[i])};
        items[count] = (struct eapp_menu_item){word(WORD_GAME_SOUND),
                                               word(arcade_muted(vm) ? WORD_OFF : WORD_ON)};
        at = choose(word(WORD_SETTINGS), items, count + 1, at);
        if (at == count) {
            arcade_mute(vm, !arcade_muted(vm));
            store_options_changed();
        } else if (at >= 0) {
            edit_option(at);
        }
    }
}

static void music_menu(void)
{
    const struct eapp_menu_item items[] = {{word(WORD_PLAY_PAUSE), NULL},
                                           {word(WORD_NEXT_SONG), NULL},
                                           {word(WORD_PREVIOUS_SONG), NULL}};
    int at = 0;
    while ((at = choose(word(WORD_MUSIC), items, 3, at)) >= 0) {
        if (at == 0)
            eapp_music_play_pause();
        else if (at == 1)
            eapp_music_next();
        else
            eapp_music_previous();
    }
}

static void show_page(const struct eapp_page_block *blocks, unsigned count)
{
    struct eapp_page page = {.blocks = blocks, .count = count, .scale = SCALE};
    struct arcade_scroll scroll = {0};
    struct eapp_input_event event;
    for (;;) {
        while (next_event(&event))
            if (eapp_page_input(&page, &event) == EAPP_MENU_BACK ||
                (event.type == EAPP_INPUT_PRESS && event.button == EAPP_BUTTON_CENTER))
                return;
        page.offset += wheel_rows(&scroll);
        if (page.offset < 0)
            page.offset = 0;
        page_draw(&page, &frame->framebuffer);
        wait_frame();
    }
}

/* The cart's help, then each option's under its title. The cart ends none of
 * these texts. Returns the blocks; without `blocks` only counts them. */
static unsigned help_blocks(struct eapp_page_block *blocks, char *out, unsigned capacity)
{
    const struct arcade_options *options = arcade_options(vm);
    const char *text;
    unsigned count = 0, at = 0;
    int bytes = arcade_help(vm, &text);
    for (int i = -1; i < options->count; i++) {
        if (i >= 0) {
            text = options->o[i].help;
            bytes = options->o[i].help_len;
        }
        if (bytes <= 0)
            continue;
        if (!blocks) {
            count++;
            continue;
        }
        const int room = (int)(capacity - at) - 1;
        if (room <= 0)
            break;
        if (bytes > room) /* cut between two letters */
            for (bytes = room; bytes && (text[bytes] & 0xc0) == 0x80; bytes--)
                ;
        if (i >= 0)
            blocks[count++] = (struct eapp_page_block){options->o[i].title, 1};
        memcpy(out + at, text, bytes);
        out[at + bytes] = 0;
        blocks[count++] = (struct eapp_page_block){out + at, 0};
        at += bytes + 1;
    }
    return count;
}

static void show_help(void)
{
    static char text[4096];
    struct eapp_page_block blocks[1 + 2 * ARCADE_OPTIONS];
    show_page(blocks, help_blocks(blocks, text, sizeof text));
}

static void show_board(int board, int rank)
{
    const struct eapp_table_column columns[] = {{"", 8, 24, EAPP_ALIGN_LEFT},
                                                {word(WORD_SCORE), 36, 110, EAPP_ALIGN_RIGHT},
                                                {word(WORD_DATE), 168, 144, EAPP_ALIGN_LEFT}};
    static char text[ARCADE_RANKS][3][20];
    const struct arcade_scores *scores = arcade_scores(vm, NULL);
    const struct arcade_board *shown = &scores->b[board];
    const char *cells[ARCADE_RANKS * 3];
    struct eapp_input_event event;
    for (int i = 0; i < shown->count; i++) {
        const struct arcade_entry *entry = &shown->e[i];
        eapp_format(text[i][0], sizeof text[i][0], "%d", i + 1);
        arcade_score_text(scores, board, entry->value, text[i][1], sizeof text[i][1]);
        text[i][2][0] = 0;
        if (entry->name[0])
            eapp_format(text[i][2], sizeof text[i][2], "%s", entry->name);
        else if (entry->date)
            eapp_format(text[i][2], sizeof text[i][2], "%04d-%02d-%02d",
                        (int)(entry->date / 10000), (int)(entry->date / 100 % 100),
                        (int)(entry->date % 100));
        for (int k = 0; k < 3; k++)
            cells[i * 3 + k] = text[i][k];
    }
    struct eapp_table table = {.title = shown->title[0] ? shown->title : word(WORD_HIGH_SCORES),
                               .columns = columns,
                               .column_count = 3,
                               .cells = cells,
                               .rows = shown->count,
                               .highlighted = rank - 1,
                               .scale = SCALE};
    for (;;) {
        while (next_event(&event))
            if (event.type == EAPP_INPUT_PRESS && event.button != EAPP_BUTTON_WHEEL)
                return;
        take_wheel(); /* the list after this one starts without these clicks */
        table_draw(&table, &frame->framebuffer);
        if (!shown->count)
            letters_draw(&frame->framebuffer, 0, 112, EAPP_SCREEN_WIDTH, word(WORD_NO_SCORES),
                         EAPP_RGB565(0xc0, 0xc0, 0xc0), SCALE, EAPP_ALIGN_CENTER);
        wait_frame();
    }
}

static void show_achievements(void)
{
    static struct eapp_page_block blocks[ARCADE_ACHIEVEMENTS * 2];
    static char titles[ARCADE_ACHIEVEMENTS][48];
    const struct arcade_scores *scores = arcade_scores(vm, NULL);
    for (int i = 0; i < scores->nach; i++) {
        const struct arcade_achievement *one = &scores->ach[i];
        eapp_format(titles[i], sizeof titles[i], one->date ? word(WORD_EARNED) : "%s", one->title);
        blocks[i * 2] = (struct eapp_page_block){titles[i], !one->date};
        blocks[i * 2 + 1] = (struct eapp_page_block){one->text, 1};
    }
    show_page(blocks, scores->nach * 2);
}

static void clear_scores(void)
{
    const struct eapp_menu_item items[] = {{word(WORD_KEEP), NULL}, {word(WORD_CLEAR), NULL}};
    struct arcade_scores *scores = arcade_scores(vm, NULL);
    if (choose(word(WORD_CLEAR_QUESTION), items, 2, 0) != 1)
        return;
    for (int i = 0; i < scores->count; i++)
        scores->b[i].count = 0;
    store_scores_changed();
}

static void scores_menu(void)
{
    static char played[40], earned[32];
    struct eapp_menu_item items[ARCADE_BOARDS + 3];
    const struct arcade_scores *scores = arcade_scores(vm, NULL);
    int at = 0;
    for (;;) {
        int count = 0, achievements = -1, clear = -1, got = 0;
        for (; count < scores->count; count++)
            items[count] = (struct eapp_menu_item){
                scores->b[count].title[0] ? scores->b[count].title : word(WORD_HIGH_SCORES), NULL};
        for (int i = 0; i < scores->nach; i++)
            got += scores->ach[i].date != 0;
        if (scores->nach) {
            eapp_format(earned, sizeof earned, word(WORD_EARNED_OF), got, scores->nach);
            achievements = count;
            items[count++] = (struct eapp_menu_item){word(WORD_ACHIEVEMENTS), earned};
        }
        if (scores->count) {
            clear = count;
            items[count++] = (struct eapp_menu_item){word(WORD_CLEAR_SCORES), NULL};
        }
        eapp_format(played, sizeof played, word(WORD_HOURS_MINUTES),
                    (unsigned)(scores->seconds / 3600), (unsigned)(scores->seconds / 60 % 60));
        items[count++] = (struct eapp_menu_item){word(WORD_TIME_PLAYED), played};
        at = choose(word(WORD_SCORES), items, count, at);
        if (at < 0)
            return;
        if (at < scores->count)
            show_board(at, 0);
        else if (at == achievements)
            show_achievements();
        else if (at == clear)
            clear_scores();
    }
}

void show_scores(int board, int rank)
{
    forget_input();
    show_board(board, rank);
}

enum outcome pause_menu(void)
{
    enum { RESUME, ITEM, SETTINGS, SCORES, HELP, MUSIC, START_AGAIN, LEAVE };
    static char labels[CART_ITEMS][32];
    struct eapp_menu_item items[CART_ITEMS + 7];
    uint8_t kinds[CART_ITEMS + 7], numbers[CART_ITEMS];
    int at = 0;
    forget_input();
    for (;;) {
        const struct arcade_scores *scores = arcade_scores(vm, NULL);
        int count = 0, own = 0;
#define ROW(kind, text) (kinds[count] = (kind), items[count++] = (struct eapp_menu_item){text, NULL})
        ROW(RESUME, word(WORD_RESUME));
        for (int i = 1; i <= CART_ITEMS; i++) {
            if (!arcade_menu_item(vm, i, labels[own], sizeof labels[own]))
                continue;
            numbers[own] = i;
            ROW(ITEM, labels[own]);
            own++;
        }
        ROW(SETTINGS, word(WORD_SETTINGS));
        if (scores->count || scores->nach)
            ROW(SCORES, word(WORD_SCORES));
        if (help_blocks(NULL, NULL, 0))
            ROW(HELP, word(WORD_HELP));
        ROW(MUSIC, word(WORD_MUSIC));
        ROW(START_AGAIN, word(WORD_RESTART));
        ROW(LEAVE, word(WORD_QUIT));
#undef ROW
        at = choose(scores->cart[0] ? scores->cart : word(WORD_PAUSED), items, count, at);
        switch (at < 0 ? RESUME : kinds[at]) {
        case RESUME:
            return PLAYING;
        case SETTINGS:
            settings_menu();
            break;
        case SCORES:
            scores_menu();
            break;
        case HELP:
            show_help();
            break;
        case MUSIC:
            music_menu();
            break;
        case START_AGAIN:
            return RESTART;
        case LEAVE:
            return QUIT;
        case ITEM: {
            int kept = arcade_menu_choose(vm, numbers[at - 1], 4); /* 4 is btn()'s Select */
            if (kept < 0)
                return FAILED;
            if (!kept)
                return PLAYING;
            music_hold(1); /* the item may have changed the music */
        }
        }
    }
}
