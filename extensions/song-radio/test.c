/* SPDX-License-Identifier: GPL-3.0-only */
#include "radio.h"
#include <assert.h>

static void ranks_matches_and_spaces_artists(void)
{
    struct radio_mix mix = {.seed = {1, 1, 1, 1995}};
    int nearby, nearby_again, next_decade, other_album, unrelated;
    radio_offer(&mix, (struct radio_track){2, 3, 1, 1996}, 2, &nearby);
    radio_offer(&mix, (struct radio_track){2, 4, 1, 1997}, 3, &nearby_again);
    radio_offer(&mix, (struct radio_track){3, 5, 1, 2003}, 4, &next_decade);
    radio_offer(&mix, (struct radio_track){1, 2, 2, 2002}, 5, &other_album);
    radio_offer(&mix, (struct radio_track){4, 6, 2, 1975}, 6, &unrelated);

    assert(mix.count == 4);
    assert(mix.picks[0].artist == 2 && mix.picks[1].artist == 2);
    assert(mix.picks[2].record == &next_decade);
    assert(mix.picks[3].record == &other_album);
    radio_order(&mix);
    assert(mix.picks[0].artist == 2);
    assert(mix.picks[1].record == &next_decade);
    assert(mix.picks[2].artist == 2);
    assert(mix.picks[3].record == &other_album);
}

static void uses_artist_when_genre_is_missing(void)
{
    struct radio_mix mix = {.seed = {1, 1, 0, 1995}};
    int tracks[6], same_year, unrelated;
    for (unsigned i = 0; i < 6; ++i)
        radio_offer(&mix, (struct radio_track){1, 2, 1, 1996}, i + 1, &tracks[i]);
    radio_offer(&mix, (struct radio_track){2, 3, 0, 1995}, 7, &same_year);
    radio_offer(&mix, (struct radio_track){3, 4, 0, 0}, 8, &unrelated);

    assert(mix.count == 7);
    assert(mix.picks[6].record == &same_year);
}

static void adds_same_album_and_nearby_years_after_close_matches(void)
{
    struct radio_mix mix = {.seed = {1, 1, 1, 1995}};
    int same_genre, other_album, same_album, one_year, ten_years, eleven_years;
    radio_offer(&mix, (struct radio_track){2, 2, 1, 1995}, 1, &same_genre);
    radio_offer(&mix, (struct radio_track){1, 3, 2, 1995}, 2, &other_album);
    radio_offer(&mix, (struct radio_track){1, 1, 1, 1995}, 3, &same_album);
    radio_offer(&mix, (struct radio_track){3, 4, 2, 2005}, 4, &ten_years);
    radio_offer(&mix, (struct radio_track){4, 5, 2, 1994}, 5, &one_year);
    radio_offer(&mix, (struct radio_track){5, 6, 2, 2006}, 6, &eleven_years);

    assert(mix.count == 5);
    assert(mix.picks[0].record == &same_genre);
    assert(mix.picks[1].record == &other_album);
    assert(mix.picks[2].record == &same_album);
    assert(mix.picks[3].record == &one_year);
    assert(mix.picks[4].record == &ten_years);
}

static void limits_the_list_and_frequent_artists(void)
{
    struct radio_mix mix = {.seed = {1, 1, 1, 1995}, .salt = 42};
    int tracks[80], other_album, year_only;
    for (unsigned i = 0; i < 40; ++i)
        radio_offer(&mix, (struct radio_track){2, 2, 1, 1995}, i + 1, &tracks[i]);
    assert(mix.count == 4);
    radio_offer(&mix, (struct radio_track){3, 3, 2, 1995}, 90, &year_only);
    for (unsigned i = 40; i < 80; ++i)
        radio_offer(&mix, (struct radio_track){i, i, 1, 2001}, i + 1, &tracks[i]);
    radio_offer(&mix, (struct radio_track){1, 2, 2, 2002}, 81, &other_album);
    assert(mix.count == RADIO_TRACKS);
    radio_order(&mix);
    assert(mix.picks[mix.count - 1].record == &other_album);
    for (unsigned i = 0; i < mix.count; ++i) {
        assert(mix.picks[i].record != &year_only);
        if (i)
            assert(mix.picks[i - 1].artist != mix.picks[i].artist);
    }
}

static void relaxes_artist_limit_when_other_matches_run_out(void)
{
    struct radio_mix mix = {.seed = {1, 1, 1, 1995}};
    int tracks[RADIO_TRACKS], year_only;
    for (unsigned i = 0; i < RADIO_TRACKS; ++i)
        radio_offer(&mix, (struct radio_track){2, 2, 1, 1995}, i + 1, &tracks[i]);
    radio_offer(&mix, (struct radio_track){3, 3, 2, 1995}, 26, &year_only);

    assert(mix.count == 5);
    radio_order(&mix);
    assert(mix.count == RADIO_TRACKS);
    assert(mix.picks[1].record == &year_only);
    for (unsigned i = 0; i < mix.count; ++i)
        for (unsigned j = 0; j < i; ++j)
            assert(mix.picks[i].record != mix.picks[j].record);
}

static void keeps_separators_for_the_most_frequent_artist(void)
{
    struct radio_mix mix = {.seed = {9, 1, 1, 2000}};
    int tracks[5];
    radio_offer(&mix, (struct radio_track){1, 2, 1, 2000}, 1, &tracks[0]);
    radio_offer(&mix, (struct radio_track){2, 3, 1, 2006}, 2, &tracks[1]);
    for (unsigned i = 2; i < 5; ++i)
        radio_offer(&mix, (struct radio_track){3, 4, 1, 1988}, i + 1, &tracks[i]);

    radio_order(&mix);
    assert(mix.count == 5);
    assert(mix.picks[0].artist == 3);
    assert(mix.picks[1].artist == 1);
    assert(mix.picks[2].artist == 3);
    assert(mix.picks[3].artist == 2);
    assert(mix.picks[4].artist == 3);
}

int main(void)
{
    ranks_matches_and_spaces_artists();
    uses_artist_when_genre_is_missing();
    adds_same_album_and_nearby_years_after_close_matches();
    limits_the_list_and_frequent_artists();
    relaxes_artist_limit_when_other_matches_run_out();
    keeps_separators_for_the_most_frequent_artist();
    return 0;
}
