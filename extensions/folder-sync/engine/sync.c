// SPDX-License-Identifier: GPL-3.0-only
#include "sync.h"
#include "art.h"
#include "lists.h"
#include "row.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { READS = 65536, WRITES = 524288, WRITES_LEAST = 16384 };

/* From how many songs or covers on a stopped import saves what it has. */
enum { WORTH_SONGS = 50, WORTH_COVERS = 8 };

struct run {
    const struct sync_host *host;
    const struct sync_input *in;
    struct sync_counts *counts;
    struct songs songs;
    struct playlists lists;
    struct library library;
    struct cursor old;
    struct play_file plays;
    struct disk_file old_file, plays_file, new_file, albums_file;
    struct writer writer;
    struct order order;
    struct art art;
    unsigned char head[HEAD_BYTES];
    int has_plays;
    uint32_t done, reads;
};

static void *get(struct run *r, uint32_t bytes)
{
    return r->host->alloc(r->host->handle, bytes);
}

static void drop(struct run *r, void *memory)
{
    if (memory) {
        r->host->release(r->host->handle, memory);
    }
}

static const char no_memory[] = "not enough memory";

static enum sync_result fail(struct run *r, const char *why)
{
    if (r->songs.stopped) {
        return SYNC_STOPPED;
    }
    if (!r->counts->why) {
        r->counts->why = r->songs.failed ? no_memory : why;
        if (r->counts->why == no_memory) {
            r->counts->problem = PROBLEM_MEMORY;
        }
    }
    return SYNC_FAILED;
}

static enum sync_result not_saved(struct run *r, const char *why)
{
    r->counts->problem = PROBLEM_NOT_SAVED;
    return fail(r, why);
}

/* The library and Play Counts. A failed open never counts as a missing file. */
static const char *open_library(struct run *r)
{
    enum opened there = disk_open(&r->old_file, library_paths[FILE_LIBRARY]);
    if (there == OPEN_FAILED) {
        return "the library cannot be read";
    }
    r->old.file = disk_source(&r->old_file);
    if (there == OPENED) {
        enum result result = library_open(&r->old, &r->library);
        const unsigned char *head =
            result == COMPLETE ? record_view(&r->old, 0, 0x6c, r->old.file.size) : NULL;
        if (!head) {
            return result == IO_ERROR ? "the library cannot be read" : "the library is damaged";
        }
        if (word(head + 0x30) > 1) {
            r->counts->problem = PROBLEM_OTHER_IPOD;
            return "the library is of another iPod model";
        }
    }
    there = disk_open(&r->plays_file, library_paths[FILE_PLAYS]);
    if (there == OPEN_FAILED) {
        return "Play Counts cannot be read";
    }
    if (there == OPENED) {
        r->plays.file.file = disk_source(&r->plays_file);
        if (plays_open(&r->plays, r->library.songs) != COMPLETE) {
            return "Play Counts is damaged";
        }
        r->has_plays = 1;
    }
    return NULL;
}

/* Why the folders cannot be right, or NULL. */
static const char *doubt(const struct run *r)
{
    const struct songs *s = &r->songs;
    uint32_t music = 0, stays = 0, gone = 0, files = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        const struct known *k = known_at(s, i);
        files += k->ours && k->state != KNOWN_REMOVED;
        if (!k->ours || k->root) {
            continue;
        }
        music++;
        gone += k->state == KNOWN_REMOVED;
        stays += k->state != KNOWN_REMOVED && (k->file == NONE || !found_at(s, k->file)->root);
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        const struct found *f = found_at(s, i);
        stays += f->state != FOUND_TAKEN && !f->root;
        files += f->state == FOUND_NEW;
    }
    if (files > SONGS_MOST) {
        return "too many files";
    }
    if (music && s->missing & 1) {
        r->counts->problem = PROBLEM_NO_MUSIC;
        return "there is no Music folder";
    }
    if (gone && !stays) {
        r->counts->problem = PROBLEM_NO_MUSIC;
        return "the Music folder has no songs";
    }
    return NULL;
}

static uint32_t to_read(const struct songs *s)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        n += known_at(s, i)->state == KNOWN_UPDATE;
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        n += found_at(s, i)->state == FOUND_NEW;
    }
    return n;
}

static void skip(struct run *r, const char *path, enum tags_result why)
{
    r->counts->skipped++;
    r->counts->again |= why == TAGS_IO;
    r->host->note(r->host->handle, why == TAGS_IO ? NOTE_LATER : NOTE_SKIPPED, path,
                  why == TAGS_IO         ? "the file cannot be read"
                  : r->songs.tags->why   ? r->songs.tags->why
                  : why == TAGS_NO_AUDIO ? "it holds no audio"
                                         : "the iPod cannot play it");
}

static void changed(struct run *r, const char *path, const char *how)
{
    r->host->note(r->host->handle, NOTE_CHANGED, path, how);
}

/* Whether the library changes. Files that cannot be imported are no reason to
 * write it, so the new ones are read up to the first good one. */
static int has_work(struct run *r)
{
    struct songs *s = &r->songs;
    for (uint32_t i = 0; i < s->known.count; i++) {
        if (known_at(s, i)->state >= KNOWN_MOVED || known_at(s, i)->new_art) {
            return 1;
        }
    }
    uint32_t bytes;
    for (uint32_t i = 0; i < s->known.count && !s->stopped; i++) {
        struct known *k = known_at(s, i);
        if (k->state == KNOWN_UPDATE) {
            const struct found *f = found_at(s, k->file);
            struct row_file file = {.modified = f->modified, .size = f->size};
            if (song_build(s, text_at(s, f->path), &file, &bytes, NULL, NULL) != TAGS_IO) {
                return 1;
            }
            skip(r, text_at(s, f->path), TAGS_IO);
            k->state = KNOWN_KEEP;
        }
        songs_step(s, 0, r->reads);
    }
    for (uint32_t i = 0; i < s->found.count && !s->stopped; i++) {
        struct found *f = found_at(s, i);
        if (f->state == FOUND_NEW) {
            struct row_file file = {.modified = f->modified, .size = f->size};
            enum tags_result read = song_build(s, text_at(s, f->path), &file, &bytes, NULL, NULL);
            if (read == TAGS_OK) {
                return 1;
            }
            skip(r, text_at(s, f->path), read);
            f->state = read == TAGS_IO ? FOUND_UNREAD : FOUND_BAD;
        }
        songs_step(s, 0, r->reads);
    }
    return 0;
}

static int put_row(struct run *r, uint32_t bytes, uint32_t id)
{
    const unsigned char *row = r->songs.row;
    if (writer_add(&r->writer, r->songs.row, bytes, id)) {
        return 1;
    }
    art_own(&r->art, word(row + 0x160), (uint32_t[]){word(row + 0x70), word(row + 0x74)});
    return 0;
}

static int put_known(struct run *r, uint32_t i)
{
    struct songs *s = &r->songs;
    struct known *k = known_at(s, i);
    struct plays plays;
    int played = r->has_plays ? plays_read(&r->plays, i, &plays) : 0;
    struct edit edit = {.plays = played > 0 ? &plays : NULL};
    if (played < 0) {
        r->counts->why = "Play Counts cannot be read";
        return 1;
    }
    if (k->state == KNOWN_REMOVED) {
        r->counts->removed++;
        return 0;
    }
    if (k->state == KNOWN_UPDATE && s->ended) {
        k->state = KNOWN_KEEP;
    }
    if (k->state == KNOWN_UPDATE) {
        const struct found *f = found_at(s, k->file);
        const char *path = text_at(s, f->path);
        struct record row;
        const unsigned char *p = record_open(&r->old, k->at, r->old.file.size, "mhit", 0x9c, &row);
        uint32_t held = p ? row.body - k->at : 0, bytes;
        held = held < HEAD_BYTES ? held : HEAD_BYTES;
        if (!p || !(p = record_view(&r->old, k->at, held, row.end))) {
            r->counts->why = "the library cannot be read";
            return 1;
        }
        memcpy(r->head, p, held);
        if (k->lent && held >= 0x264) {
            put_word(r->head + 0x258, OUR_SONG);
            put_word(r->head + 0x25c, k->mark);
            put_word(r->head + 0x260, k->sound);
        }
        if (edit.plays) {
            row_plays(r->head, held, edit.plays);
        }
        struct row_file file = {.modified = f->modified, .size = f->size, .old = r->head, .old_bytes = held};
        int keep = k->again && k->art && (!k->repair_art || r->art.off);
        enum tags_result read = song_build(s, path, &file, &bytes, keep ? NULL : art_visit, &r->art);
        r->done++;
        if (read == TAGS_OK) {
            art_apply(&r->art, f->folder, r->head, held, keep);
            if (s->failed || put_row(r, bytes, k->id)) {
                return 1;
            }
            path = text_at(s, f->path);
            struct path_key now;
            path_key(path, &now);
            r->counts->updated += now.whole == k->key;
            r->counts->moved += now.whole != k->key;
            changed(r, path, now.whole == k->key ? "updated" : "moved");
            k->key = now.whole;
            k->place = r->order.count - 1;
            return 0;
        }
        skip(r, path, read);
        if (k->again && read != TAGS_IO) {
            /* An older version took the file, so the song stays as it is. */
            edit.set_mark = edit.set_sound = 1;
            edit.mark = (k->mark & 0xffff0000) | MARK_VERSION;
        } else if (read != TAGS_IO) {
            r->counts->removed++;
            return 0;
        }
        /* The song as it was, until its file can be read. */
        struct path_key now;
        path_key(path, &now);
        k->state = k->again && now.whole != k->key ? KNOWN_MOVED : KNOWN_KEEP;
    }
    if (k->state == KNOWN_MOVED) {
        edit.path = text_at(s, found_at(s, k->file)->path);
        if (!edit.set_mark) {
            edit.set_mark = edit.set_sound = k->lent;
            edit.mark = k->mark;
            edit.sound = k->sound;
        }
        r->counts->moved++;
        changed(r, edit.path, "moved");
    }
    if (k->new_art && !r->art.off) {
        const struct image *image = covers_find(&r->art.covers, k->cover);
        edit.set_art = edit.set_mark = 1;
        edit.art = k->cover;
        edit.art_bytes = image ? image->bytes : 0;
        edit.mark = k->cover ? k->mark & ~(uint32_t)MARK_NO_COVER : k->mark | MARK_NO_COVER;
        art_own(&r->art, k->cover, k->persistent);
        changed(r, "", k->cover ? "new cover" : "cover removed");
    }
    if (writer_keep(&r->writer, k->at,
                    edit.path || edit.plays || edit.set_art || edit.set_mark ? &edit : NULL)) {
        return 1;
    }
    k->place = r->order.count - 1;
    return 0;
}

static int put_found(struct run *r, uint32_t i)
{
    struct songs *s = &r->songs;
    struct found *f = found_at(s, i);
    if (f->state != FOUND_NEW || s->ended) {
        return 0;
    }
    const char *path = text_at(s, f->path);
    struct row_file file = {.modified = f->modified, .size = f->size, .added = r->in->now};
    uint32_t bytes;
    enum tags_result read = song_build(s, path, &file, &bytes, art_visit, &r->art);
    r->done++;
    if (read != TAGS_OK) {
        skip(r, path, read);
        return 0;
    }
    art_apply(&r->art, f->folder, NULL, 0, 0);
    if (s->failed || put_row(r, bytes, 0)) {
        return 1;
    }
    f->place = r->order.count - 1;
    r->counts->added++;
    changed(r, text_at(s, f->path), "added");
    return 0;
}

/* A computer wants the disk. After minutes of work the songs so far are saved
 * and the rest comes next time. */
static int stops(struct run *r)
{
    struct songs *s = &r->songs;
    if (!songs_step(s, r->done, r->reads)) {
        return 0;
    }
    if (r->counts->added + r->counts->updated < WORTH_SONGS &&
        r->art.covers.next - r->art.covers.first < WORTH_COVERS) {
        return 1;
    }
    s->stopped = 0;
    s->ended = r->counts->ended = r->counts->again = 1;
    return 0;
}

static int put_all(struct run *r)
{
    struct songs *s = &r->songs;
    uint32_t ours = 0, left = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        if (put_known(r, i) || stops(r)) {
            return 1;
        }
        const struct known *k = known_at(s, i);
        ours += k->ours;
        left += (k->ours || k->lent) && k->place != NONE;
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        if (put_found(r, i) || stops(r)) {
            return 1;
        }
    }
    if (ours && !left && !r->counts->added) {
        r->counts->why = "no song can be read";
        return 1;
    }
    r->counts->songs = r->order.count;
    s->host->saving(s->host->handle);
    if (songs_index(s, 1) || playlists_resolve(&r->lists)) {
        return 1;
    }
    struct lists lists = playlists_out(&r->lists);
    return writer_finish(&r->writer, &lists);
}

/* The new library beside the old one. */
static enum sync_result write_library(struct run *r, uint32_t new_albums)
{
    struct songs *s = &r->songs;
    uint32_t added = 0, next = 1, room = WRITES;
    for (uint32_t i = 0; i < s->found.count; i++) {
        added += found_at(s, i)->state == FOUND_NEW;
    }
    for (uint32_t i = 0; i < s->known.count; i++) {
        next = known_at(s, i)->id >= next ? known_at(s, i)->id + 1 : next;
    }
    enum sync_result result = SYNC_FAILED;
    uint32_t bytes = writer_bytes(&r->library, added, new_albums);
    void *memory = get(r, bytes);
    unsigned char *buffer = NULL;
    while (memory && !buffer && room >= WRITES_LEAST) {
        buffer = get(r, room);
        room = buffer ? room : room / 2;
    }
    if (!memory || !buffer) {
        result = fail(r, no_memory);
    } else if (disk_create(&r->new_file, library_paths[FILE_NEW]) != OPENED ||
               disk_create(&r->albums_file, library_paths[FILE_ROWS]) != OPENED) {
        result = not_saved(r, "the new library cannot be created");
    } else {
        struct file_out out = disk_out(&r->new_file);
        struct writer_setup setup = {.old = &r->old,
                                     .library = &r->library,
                                     .out = out,
                                     .spill_out = disk_out(&r->albums_file),
                                     .spill_in = disk_source(&r->albums_file),
                                     .order = &r->order,
                                     .memory = memory,
                                     .buffer = buffer,
                                     .buffer_bytes = room,
                                     .bytes = bytes,
                                     .added = added,
                                     .new_albums = new_albums,
                                     .next_song = next,
                                     .now = r->in->now,
                                     .seed = r->in->seed};
        writer_begin(&r->writer, &setup);
        if (put_all(r)) {
            result = not_saved(r, "the new library cannot be written");
        } else {
            struct source in = disk_source(&r->new_file);
            enum result sign =
                library_sign(&out, &in, writer_sum(&r->writer), r->in->device_id, buffer, room);
            result = sign == COMPLETE ? SYNC_DONE : not_saved(r, "the new library reads back wrong");
        }
    }
    disk_close(&r->new_file);
    disk_close(&r->albums_file);
    drop(r, buffer);
    drop(r, memory);
    return result;
}

static int clear(void)
{
    struct library_folder f = disk_library();
    uint32_t present = 0;
    int failed = f.list(f.handle, &present);
    if (present >> FILE_NEW & 1) {
        failed |= f.remove(f.handle, FILE_NEW);
    }
    if (present >> FILE_ROWS & 1) {
        failed |= f.remove(f.handle, FILE_ROWS);
    }
    return failed;
}

/* Before another try. */
static void start_again(struct run *r, const struct sync_counts *before)
{
    struct songs *s = &r->songs;
    clear();
    *r->counts = *before;
    r->done = 0;
    r->writer.full = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        known_at(s, i)->place = NONE;
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        found_at(s, i)->place = NONE;
    }
}

static enum sync_result write_and_install(struct run *r)
{
    struct songs *s = &r->songs;
    struct sync_counts before = *r->counts;
    /* An album has several songs mostly. One entry for each is a lot of memory. */
    uint32_t most = r->reads + 1, albums = most < 64 ? most : most / 4 + 64;
    enum sync_result result = SYNC_FAILED;
    for (int again = 1; again;) {
        result = r->art.covers.failed ? SYNC_FAILED : write_library(r, albums);
        again = 0;
        if (result == SYNC_FAILED && r->writer.full && !s->failed) {
            again = 1;
            albums = r->library.songs + most;
        } else if (result != SYNC_STOPPED && !s->failed && !r->art.off &&
                   (r->art.covers.failed || (result == SYNC_DONE && covers_finish(&r->art.covers)))) {
            /* The songs go in without covers. The next import adds those. */
            s->host->note(s->host->handle, NOTE_LATER, "iPod_Control/Artwork", "the covers cannot be saved");
            covers_close(&r->art.covers);
            r->art.off = again = 1;
            for (uint32_t i = 0; i < s->folders.count; i++) {
                ((struct folder *)s->folders.items)[i].looked = 0;
            }
        }
        if (again) {
            uint8_t later = r->art.off;
            start_again(r, &before);
            r->counts->again |= later;
            r->counts->bare = later;
        }
    }
    disk_close(&r->old_file);
    disk_close(&r->plays_file);
    if (result == SYNC_DONE) {
        struct library_folder f = disk_library();
        disk_settle();
        if (library_install(&f)) {
            result = not_saved(r, "the new library cannot be put in place");
        } else {
            r->counts->wrote = 1;
            r->counts->covers = r->art.covers.added;
        }
    }
    clear();
    return result;
}

static enum sync_result compare(struct run *r)
{
    struct songs *s = &r->songs;
    const char *why = open_library(r);
    if (why) {
        return fail(r, why);
    }
    const struct section *part = NULL;
    for (uint32_t i = 0; i < r->library.count; i++) {
        part = r->library.sections[i].kind == SECTION_SONGS ? &r->library.sections[i] : part;
    }
    if (vector_add(s, &s->known, sizeof(struct known), r->library.songs + 1)) {
        s->known.count = 0;
    }
    enum result matched = songs_match(s, &r->old, part);
    if (matched != COMPLETE) {
        return fail(r, matched == INVALID ? "the library is damaged" : "the library cannot be read");
    }
    why = doubt(r);
    if (why) {
        return fail(r, why);
    }
    if (playlists_read(&r->lists, &r->old, &r->library) != COMPLETE) {
        return fail(r, "the playlists of the library cannot be read");
    }
    art_plan(&r->art);
    if (s->stopped || s->failed) {
        return fail(r, no_memory);
    }
    r->reads = to_read(s);
    r->counts->songs = s->known.count;
    int work = has_work(r);
    if (s->stopped) {
        return SYNC_STOPPED;
    }
    r->reads = to_read(s);
    if (work) {
        return write_and_install(r);
    }
    /* The songs keep their places, so the playlists can be compared first. */
    for (uint32_t i = 0; i < s->known.count; i++) {
        known_at(s, i)->place = i;
    }
    struct vector lists = {0};
    if (s->lists.count) {
        struct sync_list *copy = vector_add(s, &lists, sizeof *copy, s->lists.count);
        if (copy) {
            memcpy(copy, s->lists.items, s->lists.count * sizeof *copy);
        }
    }
    if (songs_index(s, 1) || playlists_resolve(&r->lists)) {
        drop(r, lists.items);
        return fail(r, no_memory);
    }
    if (!r->lists.changed) {
        drop(r, lists.items);
        return SYNC_DONE;
    }
    /* Once more, while the library is written. */
    drop(r, s->lists.items);
    s->lists = lists;
    r->lists.items.count = 0;
    r->lists.changed = 0;
    for (uint32_t i = 0; i < r->lists.old.count; i++) {
        struct old_list *old = (struct old_list *)r->lists.old.items + i;
        old->claimed = old->keep = 0;
    }
    return write_and_install(r);
}

enum sync_result sync_run(const struct sync_host *host, const struct sync_input *in,
                          struct sync_counts *counts)
{
    memset(counts, 0, sizeof *counts);
    struct run *r = host->alloc(host->handle, sizeof *r);
    if (!r) {
        counts->why = no_memory;
        counts->problem = PROBLEM_MEMORY;
        return SYNC_FAILED;
    }
    memset(r, 0, sizeof *r);
    r->host = host;
    r->in = in;
    r->counts = counts;
    r->songs = (struct songs){.host = host, .in = in, .counts = counts};
    r->lists.s = &r->songs;
    r->art = (struct art){.s = &r->songs, .library = &r->old};
    r->art.covers.heap = (struct heap){host->handle, host->alloc, host->release};
    r->old.block = get(r, READS);
    r->old.room = READS;
    r->plays.file.block = get(r, BLOCK_BYTES);
    r->plays.file.room = BLOCK_BYTES;
    r->songs.tags = get(r, sizeof *r->songs.tags);
    r->songs.row = get(r, ROW_BYTES);
    enum sync_result result;
    if (!r->old.block || !r->plays.file.block || !r->songs.tags || !r->songs.row) {
        result = fail(r, no_memory);
    } else {
        struct library_folder f = disk_library();
        enum recovery state = library_recover(&f);
        result = state == RECOVER_CONFLICT ? fail(r, "Play Counts without their library")
                 : state == RECOVER_FAILED ? fail(r, "an interrupted import cannot be cleared up")
                                           : compare(r);
    }
    disk_close(&r->old_file);
    disk_close(&r->plays_file);
    playlists_free(&r->lists);
    covers_close(&r->art.covers);
    void *used[] = {r->old.block,           r->plays.file.block,  r->songs.tags,         r->songs.row,
                    r->songs.table,         r->songs.known.items, r->songs.found.items,  r->songs.texts.items,
                    r->songs.members.items, r->songs.lists.items, r->songs.folders.items};
    for (unsigned i = 0; i < sizeof used / sizeof *used; i++) {
        drop(r, used[i]);
    }
    drop(r, r);
    return result;
}
