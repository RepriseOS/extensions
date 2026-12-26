/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef SONG_RADIO_PLAYER_H
#define SONG_RADIO_PLAYER_H

enum song_radio_result {
    SONG_RADIO_UNAVAILABLE,
    SONG_RADIO_EMPTY,
    SONG_RADIO_STARTED,
};

/* Use the still-playing music item supplied by the Now Playing menu. */
int song_radio_can_start(const void *item);
enum song_radio_result song_radio_start(const void *item);

#endif
