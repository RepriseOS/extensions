/* SPDX-License-Identifier: GPL-3.0-only */

#include "player.h"

#include <string.h>

#include "shell.h"

/* Frames looked at in one go. */
#define PEEK_FRAMES 2048
#define HEARD_FRAMES 1024
/* Frames taken by the output are gone at once, and the analyser reads a tick
 * after it asked where to start. */
#define START_FRAMES 8192
/* The loudest sample of each stretch of frames, kept until it is heard. */
#define PEAK_FRAMES 256
#define PEAKS 256
/* How far the player's own position may move against the frames before it
 * counts as a seek, and how far the first sound of a place may be from where
 * it was expected. */
#define JUMP_MS 250
#define PLACE_MS 60

static struct eapp_music_output music;
static int there; /* `music` holds something */
static int track_changed; /* since player_track_changed was last asked */

/* PodBox's player states the time at which the block of sound now playing
 * began, and music_clock.c adds half of a block, 46 ms long, to it. The
 * iPod's blocks are half as long, so a quarter comes off here. */
#define BLOCK_MS 46

/* Frame `placed_frame` is at `placed_ms` of the track. The position the
 * player states runs a little slow, so times are counted in frames from
 * there on, and `drift` follows the difference. */
static uint32_t placed_frame, placed_ms, key = 1;
static int32_t drift;
/* The player states where it goes to at once, and stays there until the first
 * sound from there plays. */
static int waits;

static uint32_t ms_of(uint32_t frames)
{
    return (uint32_t)((uint64_t)frames * 1000 / music.rate);
}

/* The time in the track of `frame`, which may lie before the place. */
static uint32_t time_of(uint32_t frame)
{
    const int32_t from = (int32_t)(frame - placed_frame);
    if (from >= 0)
        return placed_ms + ms_of((uint32_t)from);
    const uint32_t before = ms_of((uint32_t)-from);
    return before < placed_ms ? placed_ms - before : 0;
}

static void place(uint32_t frame, uint32_t ms)
{
    placed_frame = frame;
    placed_ms = ms;
    drift = 0;
    waits = 1;
    key++;
}

void player_look(void)
{
    static uint32_t track, restarts;
    const uint32_t now_track = music_track_key(), position = eapp_music_position();
    const int other = now_track != track;
    there = eapp_music_output(&music) && eapp_music_state() != EAPP_MUSIC_STOPPED;
    track_changed |= other;
    track = now_track;
    if (!there)
        return;
    if (other || music.restarts != restarts) {
        restarts = music.restarts;
        place(music.next, position);
        return;
    }
    if (waits && position == placed_ms)
        return;
    const int32_t off = (int32_t)(position - time_of(music.next)) - drift;
    if (off > JUMP_MS || off < -JUMP_MS) {
        /* A seek leaves what is queued to play out first. */
        place(music.written, position);
        return;
    }
    if (waits && (off > PLACE_MS || off < -PLACE_MS))
        place(music.next, position);
    else
        drift += off / 32;
    waits = 0;
}

int player_track_changed(void)
{
    const int changed = track_changed;
    track_changed = 0;
    return changed;
}

int audio_status(void)
{
    switch (eapp_music_state()) {
    case EAPP_MUSIC_PLAYING:
        return AUDIO_STATUS_PLAY;
    case EAPP_MUSIC_PAUSED:
        return AUDIO_STATUS_PLAY | AUDIO_STATUS_PAUSE;
    default:
        return 0;
    }
}

struct mp3entry *audio_current_track(void)
{
    static struct mp3entry entry;
    entry.elapsed = 0;
    if (there) {
        const uint32_t began = time_of(music.next - music.delay);
        entry.elapsed = began > BLOCK_MS / 4 ? began - BLOCK_MS / 4 : 0;
    }
    entry.length = eapp_music_duration();
    return &entry;
}

/* ---- what is heard now ---------------------------------------------------- */

static uint16_t peaks[PEAKS];
static uint32_t peaks_from; /* the first frame the next peak covers */

static void note_peaks(const int16_t *pcm, uint32_t from, uint32_t frames)
{
    static uint32_t noted = UINT32_MAX;
    for (uint32_t i = 0; i < frames; i++) {
        const uint32_t block = (from + i) / PEAK_FRAMES;
        if (block != noted) {
            noted = block;
            peaks[block % PEAKS] = 0;
        }
        for (int c = 0; c < 2; c++) {
            const int v = pcm[i * 2 + c], size = v < 0 ? -v : v;
            if (size > peaks[block % PEAKS])
                peaks[block % PEAKS] = (uint16_t)size;
        }
    }
}

void mixer_channel_calculate_peaks(int channel, struct pcm_peaks *out)
{
    uint32_t block = peaks_from / PEAK_FRAMES, end = music.next / PEAK_FRAMES, most = 0;
    (void)channel;
    if (end - block > PEAKS / 2)
        block = end - PEAKS / 2;
    for (; there && block != end; block++)
        if (peaks[block % PEAKS] > most)
            most = peaks[block % PEAKS];
    peaks_from = music.next;
    out->left = out->right = most;
}

const int16_t *mixer_channel_get_buffer(int channel, int *frames)
{
    static int16_t pcm[HEARD_FRAMES * 2];
    (void)channel;
    *frames = there && eapp_music_state() == EAPP_MUSIC_PLAYING
                  ? (int)eapp_music_samples(music.next, pcm, HEARD_FRAMES)
                  : 0;
    return *frames ? pcm : NULL;
}

int mixer_get_frequency(void)
{
    return there ? (int)music.rate : 0;
}

/* ---- what is still to come ------------------------------------------------ */

size_t pcmbuf_peek_start(void)
{
    const uint32_t ahead = there ? music.written - music.next : 0;
    const uint32_t start = music.next + (ahead < START_FRAMES ? ahead : START_FRAMES);
    if (!there)
        return 0;
    return (int32_t)(placed_frame - start) > 0 ? placed_frame : start;
}

bool pcmbuf_peek_valid(size_t cursor)
{
    return there && (uint32_t)(music.written - (uint32_t)cursor) <= music.written - music.next;
}

bool pcmbuf_peek_next(size_t *cursor, struct pcmbuf_peek *peek)
{
    static int16_t pcm[PEEK_FRAMES * 2];
    const uint32_t from = (uint32_t)*cursor;
    if (!pcmbuf_peek_valid(from))
        return false;
    const uint32_t frames = eapp_music_samples(from, pcm, PEEK_FRAMES);
    if (!frames)
        return false;
    note_peaks(pcm, from, frames);
    peek->pcm = pcm;
    peek->frames = (int)frames;
    peek->elapsed = time_of(from);
    peek->pos_key = key;
    *cursor = from + frames;
    return true;
}

unsigned int pcmbuf_peek_lead_ms(size_t cursor)
{
    return pcmbuf_peek_valid(cursor) ? ms_of((uint32_t)cursor - music.next) : 0;
}

unsigned int pcmbuf_lookahead_ms(void)
{
    return there ? ms_of(music.written - music.next) : 0;
}

unsigned int pcmbuf_get_frequency(void)
{
    return there ? music.rate : 0;
}

unsigned int pcmbuf_get_position_key(void)
{
    return key;
}
