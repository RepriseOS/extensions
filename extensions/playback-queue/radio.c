/* SPDX-License-Identifier: GPL-3.0-only */
#include "radio.h"

#define TRACKS_PER_ARTIST 4
#define MAX_YEAR_GAP 10

enum {
    SAME_ALBUM = MAX_YEAR_GAP + 2,
    SAME_ARTIST,
    SAME_GENRE,
    GENRE_WITHIN_TEN_YEARS,
    GENRE_WITHIN_FIVE_YEARS,
};

static unsigned similarity(struct radio_track seed, struct radio_track track)
{
    int same_artist = seed.artist && seed.artist == track.artist;
    if (same_artist && seed.album && seed.album == track.album)
        return SAME_ALBUM;

    unsigned gap = seed.year > track.year ? seed.year - track.year
                                         : track.year - seed.year;
    int nearby_year = seed.year && track.year && gap <= MAX_YEAR_GAP;
    if (seed.genre && seed.genre == track.genre) {
        if (!nearby_year)
            return SAME_GENRE;
        return gap <= 5 ? GENRE_WITHIN_FIVE_YEARS : GENRE_WITHIN_TEN_YEARS;
    }
    if (same_artist)
        return SAME_ARTIST;
    return nearby_year ? MAX_YEAR_GAP + 1 - gap : 0;
}

static void offer_pick(struct radio_pick *picks, unsigned *count, struct radio_pick pick,
                       unsigned artist_limit)
{
    unsigned end = *count;
    if (end == RADIO_TRACKS) {
        --end;
        if (pick.rank <= picks[end].rank)
            return;
    }

    if (artist_limit && pick.artist) {
        unsigned matches = 0;
        for (unsigned i = 0; i < *count; i++) {
            if (picks[i].artist == pick.artist && ++matches == artist_limit) {
                if (pick.rank <= picks[i].rank)
                    return;
                end = i;
                break;
            }
        }
    }

    unsigned position = end;
    while (position && pick.rank > picks[position - 1].rank) {
        picks[position] = picks[position - 1];
        --position;
    }
    picks[position] = pick;
    if (end == *count)
        ++*count;
}

void radio_offer(struct radio_mix *mix, struct radio_track track, uint32_t id,
                 void *record)
{
    unsigned score = similarity(mix->seed, track);
    if (!score)
        return;

    /* Vary songs with the same score without changing the similarity order. */
    uint32_t tie = (id ^ mix->salt) * 0x9e3779b1u;
    uint32_t rank = (score << 24) | (tie >> 8);
    struct radio_pick pick = {record, track.artist, rank};
    int seed_artist = track.artist && track.artist == mix->seed.artist;
    if (seed_artist && score >= SAME_ARTIST && rank > mix->seed_artist.rank)
        mix->seed_artist = pick;

    unsigned artist_limit = seed_artist && !mix->seed.genre ? 0 : TRACKS_PER_ARTIST;
    offer_pick(mix->picks, &mix->count, pick, artist_limit);
    if (mix->count < RADIO_TRACKS)
        offer_pick(mix->uncapped, &mix->uncapped_count, pick, 0);
}

static void fill_mix(struct radio_mix *mix)
{
    for (unsigned i = 0; i < mix->uncapped_count && mix->count < RADIO_TRACKS; i++) {
        struct radio_pick pick = mix->uncapped[i];
        unsigned j = 0;
        while (j < mix->count && mix->picks[j].record != pick.record)
            ++j;
        if (j == mix->count)
            mix->picks[mix->count++] = pick;
    }
}

/* An artist with more than half the remaining tracks needs this slot if
 * possible, so the other artists can separate those tracks. */
static uint32_t majority_artist(const struct radio_pick *picks, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        uint32_t artist = picks[i].artist;
        if (!artist)
            continue;
        unsigned matches = 1;
        for (unsigned j = i + 1; j < count; ++j)
            matches += picks[j].artist == artist;
        if (matches > count / 2)
            return artist;
    }
    return 0;
}

void radio_order(struct radio_mix *mix)
{
    fill_mix(mix);

    /* Keep a track by the seed artist even in a library with many genre matches. */
    if (mix->seed_artist.record && mix->count == RADIO_TRACKS) {
        unsigned i = 0;
        while (i < mix->count && mix->picks[i].artist != mix->seed.artist)
            ++i;
        if (i == mix->count)
            mix->picks[i - 1] = mix->seed_artist;
    }

    uint32_t previous = mix->seed.artist;
    for (unsigned i = 0; i < mix->count; i++) {
        uint32_t majority = majority_artist(mix->picks + i, mix->count - i);
        unsigned next = i;
        if (majority && majority != previous) {
            while (mix->picks[next].artist != majority)
                ++next;
        } else {
            while (previous && next < mix->count && mix->picks[next].artist == previous)
                ++next;
        }
        if (next == mix->count)
            next = i;
        struct radio_pick pick = mix->picks[next];
        while (next > i) {
            mix->picks[next] = mix->picks[next - 1];
            --next;
        }
        mix->picks[i] = pick;
        previous = pick.artist;
    }
}
