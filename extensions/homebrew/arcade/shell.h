/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "eapp.h"
#include "games/arcade/arcade.h"

/* shell.c. The cart runs on a stack of its own; these are for its side. */
extern struct vm *vm;
extern const struct eapp_frame *frame; /* the frame being drawn */
extern int leaving; /* the host ends the app: no more frames, `frame` is gone */

/* Shows what is drawn and returns with the next frame. */
void wait_frame(void);
/* The next button event since the last call, 0 for none. */
int next_event(struct eapp_input_event *event);
void forget_input(void);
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
/* Another number for another track. */
uint32_t music_track_key(void);
/* The persistent id of the playing track, 0 for none. */
uint64_t music_track_id(void);
int music_playing(void *ctx);
void music_control(void *ctx, int what);
extern const struct arcade_tracks cart_tracks;

/* colours.c: arcade_tracks.colours. */
int music_colours(void *ctx, uint32_t out[3]);

/* menus.c */
enum outcome { PLAYING, RESTART, QUIT, FAILED };
enum outcome pause_menu(void);
void show_scores(int board, int rank);
