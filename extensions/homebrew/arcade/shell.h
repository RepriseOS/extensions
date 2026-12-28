/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "eapp.h"
#include "eapp_ui.h"
#include "games/arcade/arcade.h"
#include "words.h"

/* shell.c. The cart runs on a stack of its own; these are for its side. */
extern struct vm *vm;
extern const struct eapp_frame *frame; /* the frame being drawn */
extern int leaving; /* the host ends the app: no more frames, `frame` is gone */

/* Shows what is drawn and returns with the next frame. */
void wait_frame(void);
/* The next button event since the last call, 0 for none. */
int next_event(struct eapp_input_event *event);
void forget_input(void);
/* The clicks the wheel turned since the last call, 96 a turn. */
int take_wheel(void);
/* Text over a dark screen until a button goes down. */
void show_text(const char *text);
/* Keeps the game's sound going through work that takes long. */
void fill_sound(void);

/* store.c: what a cart keeps, in the package's data folder. */
void store_load(void);
/* Writes what changed since the last write; `leaving` also writes the time
 * played. */
void store_write(int leaving);
void store_options_changed(void);
void store_scores_changed(void);
/* Counts the time played while on. */
void store_running(int on);
extern const struct arcade_store cart_store;

/* window.c: the arena's block at the same address in every start. Returns the
 * block itself when it cannot be mapped. */
void *window_open(void *block, uint32_t bytes);
int window_is_open(void);
/* Maps the window again when it is gone, as after a wake from deep sleep. The
 * iPod does not go to sleep by itself while a game is open. */
void window_keep(void);
void window_close(void);
/* The first bytes of the window to a file or from it, 1 when all went. */
int window_write(struct eapp_file *file, uint32_t bytes);
int window_read(struct eapp_file *file, uint32_t bytes);

/* resume.c: the game as Quit left it, in the package's data folder. */
enum resumed {
    RESUME_NONE,
    RESUME_READY,
    RESUME_SPOILT, /* the arena is overwritten: load the cart again */
};
void resume_write(void);
/* Reads it over the loaded cart and deletes the file. */
enum resumed resume_read(const struct arcade_host *host);

/* beat.c: the music's beat. Around a pause call beat_go_on, so its time is
 * not taken for music. */
void beat_start(void);
void beat_go_on(void);
void beat_tick(void);
/* Button `button` of arcade_music.press went down. */
void beat_press(int button);
void beat_forget_presses(void);
extern const struct arcade_beat cart_beat;

/* music.c: the player and the library. */
void music_tick(void);
/* Pauses the track a cart plays itself, and goes on with it. */
void music_hold(int hold);
/* Stops what the cart plays and drops its list. */
void music_end(void);
/* A number for the library's list of songs, 0 while the cart has not used it;
 * `used` says that it has. The count and some songs across the list make it. */
uint32_t music_library(int used);
/* Another number for another track. */
uint32_t music_track_key(void);
/* The persistent id of the playing track, 0 for none. */
uint64_t music_track_id(void);
int music_playing(void *ctx);
void music_control(void *ctx, int what);
extern const struct arcade_tracks cart_tracks;

/* colours.c: arcade_tracks.colours. */
int music_colours(void *ctx, uint32_t out[3]);

/* text.c: words in the language of the iPod, letters of the engine's font and
 * what eapp_ui draws with them. A structure's scale must be set. */
void words_start(void);
const char *word(enum word which);
const char *words_translate(void *ctx, const char *english);
void letters_draw(const struct eapp_framebuffer *fb, int x, int y, int width, const char *text,
                  uint16_t color, int scale, enum eapp_align align);
int letters_draw_wrapped(const struct eapp_framebuffer *fb, int x, int y, int width,
                         const char *text, uint16_t color, int scale);
void menu_draw(struct eapp_menu *menu, const struct eapp_framebuffer *fb);
void page_draw(struct eapp_page *page, const struct eapp_framebuffer *fb);
void table_draw(const struct eapp_table *table, const struct eapp_framebuffer *fb);

/* menus.c */
enum outcome { PLAYING, RESTART, QUIT, FAILED };
enum outcome pause_menu(void);
void show_scores(int board, int rank);
