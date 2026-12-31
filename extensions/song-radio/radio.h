/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PLAYBACK_QUEUE_RADIO_H
#define PLAYBACK_QUEUE_RADIO_H

#include <stdint.h>

#define RADIO_TRACKS 25

/* The artist, album and genre are string tokens from the same library. */
struct radio_track {
    uint32_t artist, album, genre;
    uint16_t year;
};

struct radio_pick {
    void *record;
    uint32_t artist, rank;
};

struct radio_mix {
    struct radio_track seed;
    uint32_t salt;
    unsigned count;
    struct radio_pick seed_artist;
    struct radio_pick picks[RADIO_TRACKS];
    unsigned uncapped_count;
    struct radio_pick uncapped[RADIO_TRACKS];
};

void radio_offer(struct radio_mix *mix, struct radio_track track, uint32_t id,
                 void *record);
/* Fill the remaining slots and order the picks, spacing out artists. */
void radio_order(struct radio_mix *mix);

#endif
