// SPDX-License-Identifier: GPL-3.0-only
#include "art.h"
#include "catalog.h"
#include "row.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

static int ready(struct art *a)
{
    if (a->off || a->covers.failed) {
        return 0;
    }
    if (a->covers.state == COVERS_CLOSED && covers_open(&a->covers) == COVERS_OFF) {
        a->s->host->note(a->s->host->handle, NOTE_LATER, "iPod_Control/Artwork/ArtworkDB", a->covers.why);
        a->s->counts->again |= a->covers.unread;
    }
    return a->covers.state == COVERS_READY;
}

void art_visit(void *context, const struct source *file, struct tags_work *work, const struct tags *t)
{
    struct art *a = context;
    struct image *image = NULL;
    a->asked = 1;
    a->image = 0;
    a->inside = COVER_LATER;
    if (ready(a)) {
        a->inside = covers_take(&a->covers, file, work, t, t ? 0 : a->modified, &image);
        a->image = image ? image->id : 0;
    }
}

/* The picture of a folder. It is read once. */
static enum cover_result of_folder(struct art *a, uint32_t index, uint32_t *id)
{
    struct songs *s = a->s;
    struct folder *f = index == NONE ? NULL : (struct folder *)s->folders.items + index;
    *id = 0;
    if (f && songs_picture(s, f)) {
        return COVER_LATER;
    }
    if (!f || !f->picture) {
        return COVER_BAD;
    }
    if (!f->looked) {
        const char *path = text_at(s, f->picture);
        a->asked = 0;
        a->modified = f->picture_time;
        int failed = !ready(a) || s->host->picture(s->host->handle, path, art_visit, a) || !a->asked;
        f->result = (uint8_t)(failed ? COVER_LATER : a->inside);
        f->image = failed ? 0 : a->image;
        f->looked = 1;
        if (f->result != COVER_SET) {
            s->host->note(s->host->handle, f->result == COVER_LATER ? NOTE_LATER : NOTE_SKIPPED, path,
                          f->result == COVER_LATER ? "the picture cannot be read"
                                                   : "it is no JPEG or PNG picture this can read");
        }
    }
    *id = f->image;
    return (enum cover_result)f->result;
}

static int same_picture(const struct art *a, const struct folder *f, uint32_t id)
{
    const struct image *image = covers_find(&a->covers, id);
    return image && image->bytes == f->picture_size &&
           (!image->modified || image->modified == f->picture_time);
}

static int visit_path(void *context, const struct track *t)
{
    struct songs *s = context;
    struct path_key k;
    uint32_t path = text_add(s, t->path);
    struct found *f = vector_add(s, &s->found, sizeof *f, 1);
    if (f) {
        path_key(t->path, &k);
        *f = (struct found){.key = k.whole,
                            .path = path,
                            .size = t->size,
                            .modified = t->modified,
                            .name = k.name,
                            .parent = k.parent,
                            .place = NONE,
                            .folder = NONE,
                            .state = FOUND_TAKEN};
    }
    return 0;
}

static void read_again(struct art *a, struct track *row)
{
    struct songs *s = a->s;
    for (uint32_t i = 0; i < s->known.count && !s->failed; i++) {
        struct known *k = known_at(s, i);
        int older = (k->mark & 0xffff) < MARK_VERSION;
        if (!(k->ours || k->lent) || k->root == 1 || k->hidden || k->state > KNOWN_MOVED ||
            k->state == KNOWN_UPDATE || (k->state == KNOWN_KEEP && !k->ours)) {
            continue;
        }
        int missing_cover = k->art && ready(a) && !covers_find(&a->covers, k->art);
        if (!missing_cover && !older && ((k->mark & MARK_READ) || !ready(a))) {
            continue;
        }
        if (k->state != KNOWN_MOVED) {
            uint32_t at = s->found.count;
            catalog_row(a->library, k->at, row, visit_path, s);
            if (s->found.count == at) {
                continue;
            }
            found_at(s, at)->folder = k->folder;
            found_at(s, at)->root = k->root;
            k->file = at;
        }
        k->state = KNOWN_UPDATE;
        k->again = (uint8_t)(older || missing_cover);
        k->repair_art = (uint8_t)missing_cover;
    }
}

void art_plan(struct art *a)
{
    struct songs *s = a->s;
    struct track *row = s->host->alloc(s->host->handle, sizeof *row);
    if (!row) {
        s->failed = 1;
        return;
    }
    for (uint32_t i = 0; i < s->known.count; i++) {
        const struct known *k = known_at(s, i);
        a->covers.next = k->art >= a->covers.next ? k->art + 1 : a->covers.next;
    }
    read_again(a, row);
    s->host->release(s->host->handle, row);
    for (uint32_t i = 0; i < s->known.count && !s->failed; i++) {
        struct known *k = known_at(s, i);
        uint32_t at = k->state == KNOWN_MOVED ? found_at(s, k->file)->folder : k->folder, id;
        const struct folder *f = at == NONE ? NULL : (struct folder *)s->folders.items + at;
        if (!k->ours || k->root == 1 || k->mark & MARK_COVER || k->state == KNOWN_UPDATE ||
            k->state > KNOWN_MOVED || !f || !(f->flags & TREE_CHANGED) || f->flags & TREE_UNREAD) {
            continue;
        }
        if (!f->picture) {
            k->new_art = k->art != 0;
            k->cover = 0;
            continue;
        }
        if (!ready(a) || same_picture(a, f, k->art)) {
            continue;
        }
        enum cover_result r = of_folder(a, at, &id);
        s->counts->again |= r == COVER_LATER;
        k->new_art = r == COVER_SET && id != k->art;
        k->cover = id;
        if (songs_step(s, 0, 0)) {
            return;
        }
    }
}

void art_apply(struct art *a, uint32_t folder, const unsigned char *old, uint32_t old_bytes, int keep)
{
    struct songs *s = a->s;
    unsigned char *h = s->row;
    uint32_t id = 0, mark = word(h + 0x25c);
    enum cover_result r = COVER_BAD;
    if (s->tags->video) {
        r = COVER_LATER; /* what another program put there stays */
    } else if (keep) {
        r = COVER_LATER;
        mark &= ~(uint32_t)MARK_NO_COVER;
        put_word(h + 0x25c, s->tags->cover ? mark | MARK_COVER : mark);
    } else {
        if (s->tags->cover) {
            r = a->asked ? a->inside : COVER_LATER;
            id = a->image;
            mark |= r == COVER_SET ? MARK_COVER : 0;
        }
        if (r == COVER_BAD) {
            r = of_folder(a, folder, &id);
        }
        if (r == COVER_LATER) {
            mark &= ~(uint32_t)MARK_READ;
            s->counts->again |= ready(a);
        } else if (r == COVER_SET) {
            mark &= ~(uint32_t)MARK_NO_COVER;
        }
        put_word(h + 0x25c, mark);
    }
    a->asked = 0;
    if (r == COVER_SET) {
        const struct image *image = covers_find(&a->covers, id);
        row_cover(h, id, image ? image->bytes : 0);
    } else if (r == COVER_LATER && old && old_bytes >= 0x164) {
        h[0xa4] = old[0xa4];
        memcpy(h + 0x7c, old + 0x7c, 2);
        memcpy(h + 0x80, old + 0x80, 4);
        memcpy(h + 0x160, old + 0x160, 4);
    }
}

void art_own(struct art *a, uint32_t id, const uint32_t persistent[2])
{
    struct image *image = id >= a->covers.first ? covers_find(&a->covers, id) : NULL;
    if (image && !image->song[0] && !image->song[1]) {
        image->song[0] = persistent[0];
        image->song[1] = persistent[1];
    }
}
