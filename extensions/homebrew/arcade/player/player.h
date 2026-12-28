/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* What the beat analyser in engine/ asks of PodBox's player, answered by
 * player.c from the iPod's own. The names are PodBox's; the other headers of
 * this folder only lead here. */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eapp.h"

/* config.h: no memory is faster than another for an eApp. */
#define ICODE_ATTR
#define IBSS_ATTR

/* kernel.h */
#define HZ 100
#define current_tick ((long)(eapp_ticks_ms() / (1000 / HZ)))

/* audio.h and metadata.h */
#define AUDIO_STATUS_PLAY 1
#define AUDIO_STATUS_PAUSE 2
struct mp3entry {
    unsigned long elapsed, length;
};
int audio_status(void);
struct mp3entry *audio_current_track(void);

/* pcm.h and pcm_mixer.h: the music as it is heard. */
struct pcm_peaks {
    uint32_t left, right;
};
#define PCM_MIXER_CHAN_PLAYBACK 0
const int16_t *mixer_channel_get_buffer(int channel, int *frames);
void mixer_channel_calculate_peaks(int channel, struct pcm_peaks *peaks);
int mixer_get_frequency(void);

/* audio/pcmbuf.h: the music between what is heard and the newest there is. A
 * cursor is the number of a frame. The key changes where the frames stop
 * following on from each other. */
struct pcmbuf_peek {
    const int16_t *pcm;
    int frames;
    unsigned long elapsed;
    unsigned int pos_key;
};
size_t pcmbuf_peek_start(void);
bool pcmbuf_peek_next(size_t *cursor, struct pcmbuf_peek *peek);
bool pcmbuf_peek_valid(size_t cursor);
unsigned int pcmbuf_peek_lead_ms(size_t cursor);
unsigned int pcmbuf_lookahead_ms(void);
unsigned int pcmbuf_get_frequency(void);
unsigned int pcmbuf_get_position_key(void);

/* Not PodBox's: looks at the music once, before anything above is asked. */
void player_look(void);
/* 1 when player_look found another track than the time before. */
int player_track_changed(void);
