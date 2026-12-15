/* SPDX-License-Identifier: GPL-3.0-only */
#include "scan.h"

#define COPY(dst, src) rv_copy_utf8(dst, sizeof(dst), src)
#define FORMAT(dst, ...) rv_format(dst, sizeof(dst), __VA_ARGS__)

static struct story *page(struct recap *r, const char *heading, unsigned size,
                          unsigned theme, uint64_t id)
{
    struct story *p = r->pages + r->count++;
    p->heading = heading;
    p->theme = theme;
    p->size = size;
    p->dbid = id;
    return p;
}

static void song_title(struct scan *s, struct song song, struct story *p)
{
    p->song_title = 1;
    song_name(s, &song, p->headline);
}

static uint64_t pick(struct scan *s, struct recap *r, unsigned start, uint64_t next)
{
    uint64_t prev = r->count ? r->pages[r->count - 1].dbid : 0;
    struct song alt = s->top[0];
    for (unsigned i = 0; i < CHOICES; ++i) {
        struct song song = s->top[(start + i) % CHOICES];
        if (!song.plays || song.id == prev)
            continue;
        if (song.id != next)
            return song.id;
        alt = song;
    }
    return alt.id;
}

static void short_recap(struct scan *s, struct recap *r)
{
    struct song top = s->top[0];
    struct story *p;
    if (!s->songs) {
        p = page(r, "NO MUSIC YET", 156, 3, 0);
        COPY(p->headline, "Sync some songs");
        COPY(p->line1, "to your iPod.");
        COPY(p->line2, "Then take them for a spin.");
    } else if (s->plays == 1) {
        p = page(r, "YOUR FIRST PLAY", 190, 3, top.id);
        song_title(s, top, p);
        COPY(p->line1, "That's how it starts.");
    } else {
        p = page(r, "YOUR MUSIC IN REVIEW", 234, 3,
                 s->plays ? pick(s, r, 1, top.id) : s->first.id);
        FORMAT(p->headline, "%u plays", s->plays);
        if (!s->plays)
            COPY(p->line1, "Well, this is awkward.");
        else if (s->played == 1) {
            COPY(p->line1, "One song.");
            COPY(p->line2, "You know what you like.");
        } else if (top.plays == 1) {
            FORMAT(p->headline, "%u songs", s->played);
            COPY(p->line1, "One play each.");
            COPY(p->line2, "Still taking requests.");
        } else if (top.plays == s->top[1].plays) {
            COPY(p->line1, "Too soon to pick a favourite.");
            COPY(p->line2, "Fair enough.");
        } else
            COPY(p->line1, "Quality over quantity, right?");
        if (top.plays > s->top[1].plays) {
            p = page(r, "AN EARLY FAVOURITE", 190, 0, top.id);
            song_title(s, top, p);
            if (s->played > 1) {
                FORMAT(p->line1, "%u of your %u plays.", top.plays, s->plays);
                COPY(p->line2, "Off to a strong start.");
            } else
                COPY(p->line1, "Off to a strong start.");
        }
    }
}

static unsigned most_spots(const struct scan *s)
{
    if (!s->top[4].plays || s->top[4].plays == s->top[5].plays)
        return 0;
    unsigned best = 0;
    for (unsigned i = 0; i < 5; ++i) {
        const struct artist *artist = s->top[i].artist;
        if (!artist)
            return 0;
        unsigned spots = 1;
        for (unsigned j = i + 1; j < 5; ++j)
            spots += artist == s->top[j].artist;
        if (spots > best)
            best = spots;
    }
    return best;
}

static int opening(struct scan *s, struct recap *r, int show_song, unsigned spots)
{
    struct artist *a = NULL, *second = NULL;
    unsigned ties = 0;
    for (unsigned i = 0; i < BUCKETS; ++i) {
        for (struct artist *artist = s->buckets[i]; artist; artist = artist->next) {
            if (!artist->plays)
                continue;
            if (!a || artist->plays > a->plays) {
                second = a;
                a = artist;
                ties = 1;
            } else {
                if (artist->plays == a->plays)
                    ++ties;
                if (!second || artist->plays > second->plays)
                    second = artist;
            }
        }
    }
    uint64_t next = show_song ? s->top[0].id : 0;
    if (ties > 2)
        a = NULL;
    if (a)
        next = a->best_id == next && a->alternate ? a->alternate_id : a->best_id;
    struct story *p = page(r, "YOUR MUSIC IN REVIEW", 320, 0, pick(s, r, 5, next));
    p->stars = 1;
    FORMAT(p->headline, "%u", s->today.year);
    COPY(p->line1, "One year. One full rotation.");
    if (!a)
        return 0;

    p = page(r, ties == 2 ? "TIED FOR TOP ARTIST" : "YOUR TOP ARTIST", 190, 1, next);
    COPY(p->headline, a->name);
    unsigned share = (uint64_t)a->plays * 100 / s->plays;
    if (s->artists == 1 && a->songs >= 2 && a->plays == s->plays) {
        FORMAT(p->line1, "%u songs. One artist.", a->songs);
        COPY(p->line2, "A private concert.");
    } else if (ties == 2) {
        COPY(p->line1, second->name);
        FORMAT(p->line2, "%u plays each. Double bill.", a->plays);
    } else if (second && a->plays - second->plays == 1) {
        FORMAT(p->line1, "One play ahead of %s.", second->name);
        COPY(p->line2, "That was close.");
    } else if (spots == 5 && s->top[0].artist == a) {
        COPY(p->line1, "Your top five.");
        COPY(p->line2, "Their greatest hits.");
        return 1;
    } else if (a->songs == 1) {
        FORMAT(p->line1, "%u play%s. One song.", a->plays, a->plays == 1 ? "" : "s");
        COPY(p->line2, "You came for the single.");
    } else if (a->songs >= 10 && a->songs == a->total) {
        FORMAT(p->line1, "You played all %u songs.", a->songs);
        COPY(p->line2, "Even the deep cuts.");
    } else if (a->plays > s->plays / 2) {
        FORMAT(p->line1, "%u plays. Other artists are", a->plays);
        COPY(p->line2, "available, you know?");
    } else if (a->songs >= 50) {
        FORMAT(p->line1, "%u songs by one artist.", a->songs);
        COPY(p->line2, "Where do you even start?");
    } else if (s->plays >= 100 && share >= 1 && share <= 4) {
        FORMAT(p->line1, "First place with just %u%%.", share);
        COPY(p->line2, "A very crowded stage.");
    } else {
        FORMAT(p->line1, "%u plays across %u songs.", a->plays, a->songs);
        COPY(p->line2, "You know the deep cuts.");
    }
    return 0;
}

static void favourite(struct scan *s, struct recap *r, int combined)
{
    struct song top = s->top[0];
    unsigned n = top.plays, second = s->top[1].plays;
    struct story *p =
        page(r, n == second ? "JOINT FAVOURITE" : "MOST PLAYED SONG", 190, 2, top.id);
    song_title(s, top, p);
    FORMAT(p->line1, "%u plays.", n);
    if (combined) {
        FORMAT(p->line1, "%u plays. %u skips.", n, top.skips);
        COPY(p->line2, "Make up your mind.");
    } else if (n == second) {
        FORMAT(p->line1, "%u plays each.", n);
        COPY(p->line2, "You can have two favourites.");
    } else if (top.months) {
        FORMAT(p->line1, "%u months away.", top.months);
        COPY(p->line2, "Still number one.");
    } else if (n >= 500)
        COPY(p->line2, "Does it still surprise you?");
    else if (n >= 100)
        COPY(p->line2, "You'd know it from the first note.");
    else if (n == 99)
        COPY(p->line2, "Go on. Make it 100.");
    else if (n - second == 1)
        COPY(p->line2, "Won by a single spin.");
    else if (s->plays >= 20 && n >= s->plays - n)
        COPY(p->line2, "The rest can wait, then.");
    else if (second && n / 2 >= second)
        COPY(p->line2, "Second place needs binoculars.");
    else if (n >= 20 && !top.skips) {
        FORMAT(p->line1, "%u plays. Zero skips.", n);
        COPY(p->line2, "A keeper, then.");
    } else if (n >= 5 && n <= 9)
        COPY(p->line2, "A favourite in the making.");
    else
        COPY(p->line2, "Still feeling it?");
}

static void explored(struct scan *s, struct recap *r, uint64_t next)
{
    struct story *p = page(r, "LIBRARY EXPLORED", 300, 3, pick(s, r, 6, next));
    unsigned percent = s->played * 100 / s->songs;
    unsigned left = s->songs - s->played;
    if (percent)
        FORMAT(p->headline, "%u%%", percent);
    else
        COPY(p->headline, "<1%");
    if (!left) {
        COPY(p->line1, "Even the bonus tracks.");
        COPY(p->line2, "Impressive.");
    } else if (left == 1) {
        COPY(p->line1, "One song left.");
        COPY(p->line2, "Go on, finish the set.");
    } else if (left <= 5 && s->songs >= 50) {
        FORMAT(p->line1, "Just %u left.", left);
        COPY(p->line2, "A few more spins should do it.");
    } else if (percent < 10)
        COPY(p->line1, "There's a whole library in there.");
    else if (percent < 25)
        COPY(p->line1, "Just scratching the surface.");
    else if (percent <= 27) {
        COPY(p->line1, "A quarter down.");
        COPY(p->line2, "Three to go.");
    } else if (percent == 33 || percent == 34) {
        COPY(p->line1, "The other two thirds are getting");
        COPY(p->line2, "a little impatient.");
    } else if (percent >= 48 && percent <= 52) {
        COPY(p->line1, "Halfway through the library.");
        COPY(p->line2, "Time to flip the tape.");
    } else if (percent == 66 || percent == 67) {
        COPY(p->line1, "Two thirds down.");
        COPY(p->line2, "Getting serious now.");
    } else if (percent >= 74 && percent <= 76) {
        COPY(p->line1, "Three quarters through.");
        COPY(p->line2, "You've been busy.");
    } else if (percent >= 90) {
        FORMAT(p->line1, "%u songs to go.", left);
        COPY(p->line2, "The last few are hiding.");
    } else if (percent >= 80)
        COPY(p->line1, "Running out of hidden gems.");
    else {
        FORMAT(p->line1, "%u songs still waiting", left);
        COPY(p->line2, "for a first play.");
    }
}

static void library_pages(struct scan *s, struct recap *r, uint64_t skip_id,
                          uint64_t old_id)
{
    unsigned best = 0, decade = 0, peak = 0, ties = 0, count = 0, known = 0, other = 0;
    for (unsigned i = 0; i < YEAR_LIMIT - FIRST_YEAR; i += 10) {
        unsigned total = 0, year = i;
        for (unsigned j = i; j < i + 10; ++j) {
            total = sum(total, s->years[j]);
            if (s->years[j] > s->years[year])
                year = j;
        }
        if (!total)
            continue;
        ++count;
        known = sum(known, total);
        if (total > best) {
            best = total;
            decade = i / 10;
            peak = year;
            ties = 1;
        } else if (total == best) {
            other = FIRST_YEAR + i;
            ++ties;
        }
    }
    if (!best || ties > 2) {
        explored(s, r, skip_id);
        return;
    }
    unsigned start = FIRST_YEAR + 10 * decade;
    uint64_t era = s->decades[decade].id;
    for (unsigned i = 0; i < CHOICES; ++i) {
        const struct song *candidate = &s->top[i];
        if (candidate->year >= start && candidate->year < start + 10 &&
            candidate->id != skip_id && candidate->id != old_id &&
            candidate->id != r->pages[r->count - 1].dbid) {
            era = candidate->id;
            break;
        }
    }
    explored(s, r, era);
    struct story *p =
        page(r, ties == 2 ? "JOINT FAVOURITE DECADES" : "YOUR FAVOURITE DECADE", 276, 0,
             era);
    FORMAT(p->headline, "%us", start);
    if (ties == 2) {
        FORMAT(p->headline, "%us & %us", start, other);
        COPY(p->line1, "You kept a foot in each.");
    } else if (count == 1) {
        COPY(p->line1, "Every dated song you played");
        COPY(p->line2, "comes from this decade.");
    } else if (s->years[peak] > known / 2) {
        FORMAT(p->line1, "You left your heart in %u.", FIRST_YEAR + peak);
        COPY(p->line2, "Your iPod kept a copy.");
    } else if (count >= 4) {
        static const char *const numbers[] = {
            "Four",        "Five",        "Six",        "Seven",        "Eight",
            "Nine",        "Ten",         "Eleven",     "Twelve",       "Thirteen",
            "Fourteen",    "Fifteen",     "Sixteen",    "Seventeen",    "Eighteen",
            "Nineteen",    "Twenty",      "Twenty-one", "Twenty-two",   "Twenty-three",
            "Twenty-four", "Twenty-five", "Twenty-six", "Twenty-seven", "Twenty-eight",
            "Twenty-nine", "Thirty",
        };
        _Static_assert((YEAR_LIMIT - FIRST_YEAR) / 10 <=
                           3 + sizeof numbers / sizeof *numbers,
                       "Missing decade count");
        if (count <= 10)
            FORMAT(p->line1, "%s decades. One pocket.", numbers[count - 4]);
        else {
            FORMAT(p->line1, "%s decades.", numbers[count - 4]);
            COPY(p->line2, "One pocket.");
        }
    } else if (s->today.year >= start + 29) {
        COPY(p->line1, "Those songs have aged well.");
        COPY(p->line2, "You kept them, after all.");
    } else if (s->today.year / 10 == start / 10) {
        COPY(p->line1, "Well, look at you");
        COPY(p->line2, "keeping up with the times.");
    } else {
        COPY(p->line1, "Apparently, music peaked");
        FORMAT(p->line2, "somewhere around %u.", FIRST_YEAR + peak);
    }
}

static void skips(struct scan *s, struct recap *r)
{
    struct song song = s->skipped;
    struct story *p = page(r, "MOST SKIPPED SONG", 246, 2, song.id);
    song_title(s, song, p);
    if (song.plays / 2 >= song.skips || song.plays == song.skips) {
        FORMAT(p->line1, "%u plays. %u skips.", song.plays, song.skips);
        COPY(p->line2, song.plays == song.skips ? "A real coin toss."
                                                : "You have to be in the mood.");
    } else if (song.skips >= 10 && song.skips > song.plays) {
        FORMAT(p->line1, "%u skips. You know you can", song.skips);
        COPY(p->line2, "delete it, right?");
    } else {
        FORMAT(p->line1, "%u skips.", song.skips);
        if (!song.plays)
            COPY(p->line2, "Maybe give it a chance?");
        else if (song.skips >= 10)
            COPY(p->line2, "It's complicated.");
        else
            COPY(p->line2, "Maybe next time.");
    }
}

static void artists(struct scan *s, struct recap *r, uint64_t next)
{
    unsigned n = s->artists;
    struct story *p = page(r, "DIFFERENT ARTISTS PLAYED", 310, 1, pick(s, r, 7, next));
    FORMAT(p->headline, "%u", n);
    if (n == 2)
        COPY(p->line1, "One for each ear.");
    else if (n < 5) {
        COPY(p->line1, "You could fit the whole line-up");
        COPY(p->line2, "in a taxi.");
    } else if (n < 20) {
        COPY(p->line1, "Good luck getting them all");
        COPY(p->line2, "back for the encore.");
    } else if (n < 100) {
        COPY(p->line1, "You're going to need");
        COPY(p->line2, "a bigger stage.");
    } else if (n < 500)
        COPY(p->line1, "That's a festival.");
    else {
        COPY(p->line1, "Even the poster would");
        COPY(p->line2, "need a Click Wheel.");
    }
}

static void rediscovery(struct scan *s, struct recap *r, struct song old)
{
    struct story *p = page(r, "A FORGOTTEN FAVOURITE", 245, 3, old.id);
    song_title(s, old, p);
    if (old.months >= 24) {
        FORMAT(p->line1, "Last played in %u.", old.last_year);
        COPY(p->line2, "Ring a bell?");
    } else if (old.months == 12) {
        COPY(p->line1, "A year since the last play.");
        COPY(p->line2, "Happy anniversary.");
    } else if (old.months > 12) {
        FORMAT(p->line1, "%u months of silence.", old.months);
        COPY(p->line2, "Look who's back.");
    } else if (old.plays >= 50) {
        FORMAT(p->line1, "%u plays. %u months away.", old.plays, old.months);
        COPY(p->line2, "Remember this one?");
    } else {
        FORMAT(p->line1, "Last played %u months ago.", old.months);
        COPY(p->line2, "Fancy another spin?");
    }
}

static void closing(struct scan *s, struct recap *r, unsigned spots,
                    int mentioned_sweep)
{
    if (s->played >= 2) {
        const char *heading = "YOUR TOP FIVE SONGS";
        if (s->played < 5)
            heading = "YOUR TOP SONGS";
        else if (s->top[4].plays == s->top[5].plays)
            heading = "A FEW OF YOUR FAVOURITES";
        else if (spots == 1)
            heading = "FIVE SONGS, FIVE ARTISTS";
        else if (spots == 5 && !mentioned_sweep)
            heading = "ONE ARTIST, FIVE SONGS";
        page(r, heading, 0, 0, pick(s, r, 4, 0));
        for (unsigned i = 0; i < 5 && s->top[i].plays; i++) {
            song_name(s, &s->top[i], r->names[i]);
            FORMAT(r->counts[i], "%u play%s", s->top[i].plays,
                   s->top[i].plays == 1 ? "" : "s");
        }
    }
    struct story *p = page(r, "SEE YOU IN", 330, 1, pick(s, r, 8, 0));
    p->stars = 1;
    FORMAT(p->headline, "%u", s->today.year + 1);
    if (s->songs == s->played + 1) {
        COPY(p->line1, "You've got until then");
        COPY(p->line2, "to find that last song.");
    } else if (s->songs == s->played)
        COPY(p->line1, "Time to sync some more.");
    else if (spots == 4)
        COPY(p->line1, "Save a spot for someone new.");
    else
        COPY(p->line1, "Bring some new favourites.");
}

void build_recap(struct scan *s, struct recap *r)
{
    if (s->plays < 10) {
        short_recap(s, r);
        return;
    }

    struct song top = s->top[0];
    int show_song = top.plays > 1 && top.plays > s->top[2].plays;
    int show_skips = s->skipped.skips >= 4 && !s->skip_tie;
    int combined =
        show_skips && top.plays > s->top[1].plays && top.pos == s->skipped.pos;
    show_skips = show_skips && !combined;
    struct song old = {0};
    for (unsigned i = 0; i < 3; ++i) {
        struct song candidate = s->forgotten[i];
        if ((show_song && candidate.pos == top.pos) ||
            (show_skips && candidate.pos == s->skipped.pos))
            continue;
        old = candidate;
        break;
    }

    unsigned spots = most_spots(s);
    int mentioned_sweep = opening(s, r, show_song, spots);
    if (show_song)
        favourite(s, r, combined);
    library_pages(s, r, show_skips ? s->skipped.id : 0, old.id);
    if (show_skips)
        skips(s, r);
    if (s->artists > 1)
        artists(s, r, old.id);
    if (old.plays)
        rediscovery(s, r, old);
    closing(s, r, spots, mentioned_sweep);
}
