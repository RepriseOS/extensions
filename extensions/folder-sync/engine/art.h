// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_ART_H
#define FOLDER_ART_H
#include "covers.h"
#include "match.h"

/* Which song has which cover: the one inside the song, or else the picture in
 * its folder. */
struct art {
    struct songs *s;
    struct cursor *library;
    struct covers covers;
    int off;   /* no covers in this import: they come with the next one */
    int asked; /* the song that is read has a cover inside */
    enum cover_result inside;
    uint32_t image, modified;
};

/* After songs_match: the songs that get another cover while their files stay
 * as they are. A song whose cover an earlier import left out is read again. */
void art_plan(struct art *);
/* Puts the cover into the row that song_build made. folder: of its file.
 * old: the head of the row it replaces, or NULL. */
void art_apply(struct art *, uint32_t folder, const unsigned char *old, uint32_t old_bytes, int keep);
/* After the row has its persistent ID. */
void art_own(struct art *, uint32_t id, const uint32_t persistent[2]);
/* The visitor for song_build. */
void art_visit(void *art, const struct source *, struct tags_work *, const struct tags *);
#endif
