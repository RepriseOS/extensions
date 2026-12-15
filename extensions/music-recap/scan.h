/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "recap.h"
#include "reader.h"

struct song {
    uint64_t id;
    unsigned plays, skips, pos, end, year, months, last_year;
    struct artist *artist;
};

struct artist {
    struct artist *next;
    unsigned plays, songs, total, best, alternate;
    uint64_t best_id, alternate_id;
    char name[];
};

struct pool {
    struct pool *next;
    unsigned used;
    uint64_t data[1024];
};

enum { FIRST_YEAR = 1800, YEAR_LIMIT = 2100, BUCKETS = 1024, CHOICES = 10 };

struct scan {
    struct reader reader;
    unsigned pos, end, remaining;
    int no_memory;
    struct recap_date today;
    unsigned songs, played, plays, artists, skip_tie;
    struct artist *buckets[BUCKETS];
    struct pool *pool;
    struct song top[CHOICES], skipped, forgotten[3], first;
    unsigned years[YEAR_LIMIT - FIRST_YEAR];
    struct song decades[(YEAR_LIMIT - FIRST_YEAR) / 10];
};

static inline unsigned sum(unsigned a, unsigned b)
{
    return a + b < a ? ~0u : a + b;
}

void song_name(struct scan *s, const struct song *song, char *out);
void build_recap(struct scan *s, struct recap *r);
