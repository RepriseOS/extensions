/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

struct sync_context ls_state;

struct import_plan {
    int fresh;
    int old_audio;
    int old_music;
    int managed;
    int music_count;
    int lists_missing;
    int to_parse;
    int unordered;
    uint32_t next_id;    /* Last assigned ID */
    size_t scratch_mark; /* Tag scratch checkpoint */
    const char *index_error;
};

static int load_library(struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;
    int fd, i;
    uint8_t *cache;
    uint32_t last_art;

    if (ls_state.arena == NULL || !ls_state.capacity) {
        ls_state.failed_request = 3u << 20;
        return no_memory();
    }
    if (!ls_path(ls_state.db_path, sizeof(ls_state.db_path), o->root, "/iPod_Control/iTunes/iTunesDB") ||
        !ls_path(ls_state.row_path, sizeof(ls_state.row_path), ls_state.db_path, ".rfs-rows") ||
        !ls_path(ls_state.new_path, sizeof(ls_state.new_path), ls_state.db_path, ".rfs-new") ||
        !ls_path(ls_state.backup_path, sizeof(ls_state.backup_path), ls_state.db_path, ".rfs-old") ||
        !ls_path(ls_state.counts_path, sizeof(ls_state.counts_path), o->root,
                 "/iPod_Control/iTunes/Play Counts") ||
        !ls_path(ls_state.pending_path, sizeof(ls_state.pending_path), ls_state.counts_path,
                 ".rfs-pending")) {
        return fail("library path too long");
    }

    ls_state.stage = "open library";
    fd = restore_library();
    plan->fresh = fd == LS_MISSING;
    if (fd < 0 && !plan->fresh) {
        return fail("cannot open library");
    }

    ls_remove(ls_state.new_path);
    ls_remove(ls_state.row_path);
    ls_state.source.fd = fd;

    NEW(cache, WINDOW + ALIGNMENT - 1);
    ls_state.source.data = aligned_buffer(cache);
    if (plan->fresh) {
        empty_library();
    } else {
        long n = ls_fsize(fd);

        if (n < 0x100 || (unsigned long)n > MAX_DB_SIZE) {
            return fail("iTunesDB size bad");
        }

        ls_state.source.size = r->db_bytes = n;
    }

    ls_state.stage = "read database";
    if (parse_db() < 0) {
        return -1;
    }

    last_art = 0;

    for (i = 0; i < ls_state.old_count; ++i) {
        const struct track *track = &ls_state.old_tracks[i];

        if (track->id > plan->next_id) {
            plan->next_id = track->id;
        }
        if (!track->ours) {
            continue;
        }

        ++plan->managed;
        if (track->info->art > last_art) {
            last_art = track->info->art;
        }
        if (track->info->type == M4V_TYPE) {
            continue;
        }

        ++plan->old_audio;
        if (!track->in_playlists) {
            ++plan->old_music;
        }
    }

    plan->index_error =
        last_art ? restore_covers(o->root, ls_state.arena + ls_state.used,
                                  ls_state.capacity - ls_state.used - ls_state.scratch_used, last_art)
                 : NULL;
    if (plan->index_error != NULL) {
        r->art_error = plan->index_error;
    }
    if (!plan->fresh) {
        ls_state.id_counter = plan->next_id;
    }

    return 0;
}

static int scan_roots(struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;
    void *directory;
    size_t tsave_scan;

    ls_state.stage = "scan folders";
    tsave_scan = ls_state.scratch_used;
    TNEW(ls_state.entries, MAXDE * sizeof(*ls_state.entries));

    ls_status(LS_SCANNING_MUSIC);
    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s/Music", o->root);
    directory = ls_opendir(ls_state.full_path);
    if (directory != NULL) {
        ls_closedir(directory);
        LS_FORMAT(ls_state.relative_path, sizeof(ls_state.relative_path), "/Music");
        if (scan(6, 0) < 0) {
            return -1;
        }
    } else {
        dir_failure("/Music");
        ls_state.music_missing = 1;
        if (plan->old_music > 0) {
            return fail("can't open /Music");
        }
    }

    plan->music_count = ls_state.file_count;
    /* A missing root could be a directory I/O failure. */
    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s/TV Shows", o->root);
    directory = ls_opendir(ls_state.full_path);
    if (directory != NULL) {
        ls_closedir(directory);
        ls_status(LS_SCANNING_SHOWS);
        LS_FORMAT(ls_state.relative_path, sizeof(ls_state.relative_path), "/TV Shows");
        ls_state.scanning_video = 1;
        if (scan(9, 0) < 0) {
            return -1;
        }

        ls_state.scanning_video = 0;
    } else if (plan->managed > plan->old_audio) {
        dir_failure("/TV Shows");
        return fail("cannot open /TV Shows");
    }

    r->videos = ls_state.file_count - plan->music_count;
    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s/Playlists", o->root);
    directory = ls_opendir(ls_state.full_path);
    if (directory == NULL) {
        plan->lists_missing = ls_state.partial_lists = 1;
    } else {
        ls_closedir(directory);
        ls_state.in_playlist_root = 1;
        LS_FORMAT(ls_state.relative_path, sizeof(ls_state.relative_path), "/Playlists");
        if (scan(10, 0) < 0) {
            return -1;
        }
    }

    r->audio = ls_state.file_count - r->videos;
    if (ls_state.playlist_count) {
        ls_qsort(ls_state.playlists, ls_state.playlist_count, sizeof(*ls_state.playlists),
                 compare_playlist_paths);
    }

    ls_state.scratch_used = tsave_scan;
    ls_state.entries = NULL;

    if (compact_files() < 0) {
        return -1;
    }
    if (!r->audio && plan->old_audio && !ls_state.partial_music) {
        /* An empty or missing /Music is more likely a read failure than an intent to drop the library. */
        r->error = LS_NO_MUSIC;
        LS_FORMAT(r->msg, sizeof(r->msg), "no music found, keeping %d tracks", plan->old_audio);
        return -1;
    }

    ls_state.stage = "match playlists";
    if (match_playlists() < 0) {
        return -1;
    }

    r->playlists = ls_state.playlist_count;
    return 0;
}

static void drop_files(void)
{
    int count = 0;
    for (int f = 0; f < ls_state.file_count; ++f) {
        if (ls_state.files[f].old != -2) {
            ls_state.files[count++] = ls_state.files[f];
        }
    }

    ls_state.file_count = count;
}

static int match_tracks(const struct import_plan *plan)
{

    ls_state.stage = "match tracks";
    if (match_files() < 0 || retain_unreadable() < 0) {
        return -1;
    }

    if (!ls_state.result->audio && plan->old_audio) {
        for (int i = 0; i < ls_state.old_count; ++i) {
            const struct track *track = &ls_state.old_tracks[i];
            if (track->ours && track->info->type != M4V_TYPE && !track->deferred) {
                return fail("incomplete directory scan");
            }
        }
    }

    drop_files();
    return 0;
}

static int check_moves(struct import_plan *plan)
{
    size_t avail, move_scratch;

    ls_status(LS_CHECKING_MOVES);
    plan->scratch_mark = ls_state.scratch_used;
    avail = ls_state.capacity - ls_state.used - ls_state.scratch_used;
    if (avail >= (size_t)TAGLIM + (256u << 10)) {
        ls_state.tagbuf_cap = TAGLIM;
    } else if (avail >= (256u << 10) + (64u << 10)) {
        ls_state.tagbuf_cap = 256u << 10;
    } else {
        ls_state.tagbuf_cap = 64u << 10;
    }

    TNEW(ls_state.tagbuf, ls_state.tagbuf_cap);

    ls_state.stage = "check moves";
    move_scratch = ls_state.scratch_used;
    if (match_renames() < 0) {
        return -1;
    }
    drop_files();
    if (relink_moves() < 0) {
        return -1;
    }

    ls_state.scratch_used = move_scratch;

    for (int f = 0; f < ls_state.file_count; ++f) {
        const struct media_file *file = &ls_state.files[f];
        const struct track *old = file->old >= 0 ? &ls_state.old_tracks[file->old] : NULL;
        size_t check = ls_state.scratch_used;

        if (file->renamed && !missing_track(old, file->path)) {
            return fail("incomplete directory scan");
        }

        ls_state.scratch_used = check;

        if (old == NULL || file->renamed || old->info->bytes != file->size ||
            old->info->mtime != mac_time(file->mtime) || old->info->rebuild || needs_art(file, old)) {
            ++plan->to_parse;
        }
    }

    return 0;
}

static int check_removals(const struct import_plan *plan)
{
    struct ls_result *r = ls_state.result;

    for (int i = 0; i < ls_state.old_count; ++i) {
        struct track *track = &ls_state.old_tracks[i];
        size_t check;

        if (!track->ours || track->used) {
            continue;
        }

        /* Moves between roots must be matched before we protect inaccessible tracks. */
        if (ls_state.unread_music || (plan->lists_missing && track->in_playlists)) {
            track->used = track->deferred = 1;
            ++r->kept;
            continue;
        }
        if (!plan->music_count && !track->in_playlists && track->info->type != M4V_TYPE) {
            return fail("incomplete directory scan");
        }

        check = ls_state.scratch_used;
        if (!missing_track(track, NULL)) {
            return fail("incomplete directory scan");
        }

        ls_state.scratch_used = check;
        ++r->removed;
    }
    return 0;
}

/* Return 1 to update, 0 if idle, or -1 on error. */
static int plan_changes(struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;

    if (!ls_state.file_count && !plan->managed && !ls_state.pl_changed) {
        r->tracks = ls_state.old_count;
        return 0;
    }

    if (match_tracks(plan) < 0 || check_moves(plan) < 0 || check_removals(plan) < 0) {
        return -1;
    }

    if (plan->to_parse || r->removed || ls_state.pl_changed) {
        for (int i = 1; i < ls_state.old_count; ++i) {
            if (ls_state.old_tracks[i].id <= ls_state.old_tracks[i - 1].id) {
                plan->unordered = 1;
                break;
            }
        }
        return 1;
    }

    r->kept += ls_state.file_count;

    for (int f = 0; f < ls_state.file_count; ++f) {
        const struct track *old = &ls_state.old_tracks[ls_state.files[f].old];

        if (old->info->flags & LS_F_NOALBUM) {
            ++r->noalbum;
        }
    }

    r->tracks = ls_state.old_count;
    if (o->progress != NULL) {
        o->progress(ls_state.file_count, ls_state.file_count);
    }

    ls_state.scratch_used = plan->scratch_mark;
    return 0;
}

static int prepare_update(const struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;

    /* Refuse to write over a signed database that belongs to another iPod.
     * Unsigned databases (all-zero hash58, e.g. QEMU SHA1_ZERO=1) keep zero hash58. */
    ls_state.stage = "check signature";
    if (read_le16(ls_state.header + 0x30) > 1) {
        return fail("unsupported database signature");
    }

    ls_state.unsigned_db = !plan->fresh && is_zero20(ls_state.header + 0x58);
    if (!plan->fresh && !ls_state.unsigned_db) {
        uint8_t hs[20];
        struct h58_ctx hash;
        h58_init(&hash, o->fwid);
        for (uint32_t pos = 0; pos < ls_state.source.size; pos += WINDOW) {
            uint32_t len = ls_state.source.size - pos;
            const uint8_t *data;

            if (len > WINDOW) {
                len = WINDOW;
            }
            if (stopped()) {
                return stop_sync();
            }
            data = db_at(pos, len);
            if (data == NULL) {
                return -1;
            }
            h58_upd(&hash, pos, data, len);
        }
        h58_fin(&hash, hs);
        if (memcmp(hs, ls_state.header + 0x58, 20)) {
            r->error = LS_OTHER_IPOD;
            return fail("iTunesDB signature doesn't match this iPod");
        }
    }
    if (ls_state.tmpl_hl < LS_MARK + 16) {
        return fail("iTunesDB track header too short");
    }

    ls_state.stage = plan->fresh ? "create library" : "read Play Counts";
    if (plan->fresh) {
        if (!ls_path(ls_state.full_path, sizeof(ls_state.full_path), o->root, "/iPod_Control") ||
            !ls_ensure_directory(ls_state.full_path) ||
            !ls_path(ls_state.full_path, sizeof(ls_state.full_path), o->root, "/iPod_Control/iTunes") ||
            !ls_ensure_directory(ls_state.full_path)) {
            return fail("cannot create library folder");
        }
    } else if ((r->playcounts = merge_playcounts(ls_state.counts_path)) < 0) {
        return fail("invalid Play Counts");
    }

    ls_state.stage = "read albums";
    if (load_albums() < 0) {
        return -1;
    }
    return 0;
}

static int reuse_artwork(struct media_file *file, const struct track *old)
{
    if (needs_art(file, old)) {
        if (stopped()) {
            return stop_sync();
        }
        if (!recover_cover(file)) {
            artwork_failed(file);
        }
    } else if (old->info->flags & LS_F_EMBEDDED) {
        file->cover = NULL;
    }
    return 0;
}

static int import_file(struct import_plan *plan, struct media_file *file)
{
    struct ls_result *r = ls_state.result;
    struct track *old = file->old >= 0 ? &ls_state.old_tracks[file->old] : NULL;
    int same =
        old && !file->renamed && old->info->bytes == file->size && old->info->mtime == mac_time(file->mtime);
    struct track previous;
    size_t saved;
    int rc;

    if (same && !old->info->rebuild) {
        file->row = &ls_state.tracks[ls_state.track_count];
        old->info->path = file->path;
        if (reuse_artwork(file, old) < 0) {
            return -1;
        }
        ls_state.tracks[ls_state.track_count++] = *old;
        ++r->kept;
        if (old->info->flags & LS_F_NOALBUM) {
            ++r->noalbum;
        }
        return 0;
    }

    if (stopped()) {
        return stop_sync();
    }

    saved = ls_state.scratch_used;
    if (old != NULL) {
        previous = *old;
        TNEW(previous.h, 0x164);
        if (db_copy(old->offset, previous.h, 0x164) < 0) {
            return -1;
        }
        if (old->counts != NULL) {
            apply_counts(previous.h, old->counts);
        }
    }

    ls_state.skip_reason[0] = 0;
    rc = make_track(file, old != NULL ? old->id : plan->next_id + 1, old != NULL ? &previous : NULL);
    ls_state.scratch_used = saved;
    if (rc < 0) {
        ls_diagnostic("failed track | %s", file->path);
        return -1;
    }
    if (!rc) {
        /* Keep the existing entry on a transient read failure. */
        ++r->skipped;
        ls_diagnostic("skip%s %s | %s", old != NULL ? " (kept old entry)" : "",
                      ls_state.skip_reason[0] ? ls_state.skip_reason : "invalid or unreadable media header",
                      file->path);
        if (old != NULL) {
            ls_state.tracks[ls_state.track_count++] = *old;
            ++r->kept;
        }
        return 0;
    }

    file->row = &ls_state.tracks[ls_state.track_count - 1];
    file->row->info->path = file->path;
    if (old == NULL) {
        ++r->added;
        ++plan->next_id;
    } else if (file->renamed) {
        ++r->renamed;
        if (old->info == NULL) {
            --r->unmatched_desktop;
            ls_diagnostic("relinked from previous database id=%u | %s", old->id, file->path);
        }
    } else if (same) {
        ++r->migrated;
    } else {
        ++r->updated;
    }

    return 0;
}

static int has_imported_audio(void)
{
    for (int i = 0; i < ls_state.track_count; ++i) {
        const struct track *track = &ls_state.tracks[i];

        if (track->ours && track->info->type != M4V_TYPE) {
            return 1;
        }
    }
    return 0;
}

static int import_tracks(struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;
    int i;

    ls_state.stage = "parse tracks";
    if (o->progress != NULL) {
        o->progress(0, ls_state.file_count);
    }

    /* Reserve space for indexes as well as variable-length metadata. */
    ls_state.stage_rows =
        (size_t)plan->to_parse > (ls_state.capacity - ls_state.used - ls_state.scratch_used) / 4096;
    ls_diagnostic("to_parse=%d staging=%s", plan->to_parse, ls_state.stage_rows ? "disk" : "memory");
    NEW(ls_state.tracks,
        (ls_state.old_count - plan->managed + r->kept + ls_state.file_count + 1) * sizeof(*ls_state.tracks));

    for (i = 0; i < ls_state.old_count; ++i) {
        if (!ls_state.old_tracks[i].ours || ls_state.old_tracks[i].deferred) {
            ls_state.tracks[ls_state.track_count++] = ls_state.old_tracks[i];
        }
    }

    for (int f = 0; f < ls_state.file_count; ++f) {
        if (o->progress != NULL && !(f & 7)) {
            o->progress(f, ls_state.file_count);
        }
        if (import_file(plan, &ls_state.files[f]) < 0) {
            return -1;
        }
    }

    ls_state.scratch_used = plan->scratch_mark;
    ls_state.tagbuf = NULL;

    if (plan->old_audio && r->removed && r->skipped && !has_imported_audio()) {
        return fail("no readable songs, keeping library");
    }

    ls_state.stage = "verify temporary tracks";
    if (reopen_rows() < 0) {
        return -1;
    }
    if (o->progress != NULL) {
        o->progress(ls_state.file_count, ls_state.file_count);
    }

    r->tracks = ls_state.track_count;
    return 0;
}

static void link_covers(const struct import_plan *plan)
{
    const struct ls_opts *o = ls_state.options;
    struct ls_result *r = ls_state.result;
    int pending_covers = 0;

    ls_state.stage = "artwork";
    if (ls_state.covers == NULL) {
        return;
    }

    for (int f = 0; f < ls_state.file_count; ++f) {
        struct cover *c = ls_state.files[f].cover;
        struct imported *row = ls_state.files[f].row != NULL ? ls_state.files[f].row->info : NULL;
        uint32_t art;

        if (c == NULL || row == NULL) {
            continue;
        }

        art = row->art;
        if (art && (row->flags & LS_F_TRACK_ART) && !c->offset && row->stamp == c->stamp) {
            c->id = art;
            c->size = row->art_size;
        } else if (c->path != NULL && c->owner == NULL &&
                   (!(row->flags & LS_F_TRACK_ART) || c->offset || row->stamp != c->stamp)) {
            c->owner = ls_state.files[f].row->dbid;
            ++pending_covers;
        }
    }

    if (pending_covers && plan->index_error && o->art_progress) {
        o->art_progress(0, pending_covers);
    }
    if (pending_covers && plan->index_error == NULL) {
        const char *error;

        ls_status(LS_PREPARING_ARTWORK);
        error = write_covers(o, ls_state.covers, ls_state.arena + ls_state.used,
                             ls_state.capacity - ls_state.used);
        if (error != NULL) {
            r->art_error = error;
        }
    }

    for (int f = 0; f < ls_state.file_count; ++f) {
        struct cover *c = ls_state.files[f].cover;
        struct imported *row = ls_state.files[f].row != NULL ? ls_state.files[f].row->info : NULL;
        uint16_t flags;
        uint16_t checked;
        int changed;

        if (c != NULL && c->folder != NULL && !c->size) {
            c = c->folder;
        }
        if (c == NULL || row == NULL || (!c->id && r->art_error != NULL)) {
            continue;
        }

        flags = row->flags;
        checked = (flags | LS_F_ART_CHECKED | LS_F_TRACK_ART) & ~LS_F_EMBEDDED;
        if (c->offset && c->id) {
            checked |= LS_F_EMBEDDED;
        }
        if (c->id) {
            checked &= ~LS_F_NO_COVER;
        } else {
            checked |= LS_F_NO_COVER;
        }

        changed = flags != checked || row->stamp != c->stamp;
        if (row->art != c->id) {
            row->art = c->id;
            row->art_size = c->id ? c->size : 0;
            row->art_changed = 1;
            changed = 1;
        }
        if (changed && ls_state.files[f].old >= 0) {
            ++r->migrated;
        }

        row->flags = checked;
        row->stamp = c->stamp;
    }
}

static int write_library(const struct import_plan *plan)
{
    struct ls_result *r = ls_state.result;
    int tracks_changed = r->added || r->updated || r->renamed || r->migrated || r->removed || plan->unordered;

    if (!tracks_changed && !ls_state.pl_changed) {
        return 0;
    }
    if (plan->unordered) {
        r->reordered = 1;
    }

    /* Sort indexes and playlist items depend on ascending track IDs. */
    ls_qsort(ls_state.tracks, ls_state.track_count, sizeof(*ls_state.tracks), trk_id_cmp);

    ls_state.stage = "resolve playlists";
    if (resolve_playlists() < 0) {
        return -1;
    }
    if (!tracks_changed && !ls_state.pl_changed) {
        return 0;
    }

    ls_state.stage = "build indexes";
    ls_status(LS_WRITING_LIBRARY);
    if (build_db(ls_state.new_path) < 0) {
        ls_remove(ls_state.new_path);
        return -1;
    }

    return install_library(plan->fresh);
}

static int sync_library(struct import_plan *plan)
{
    int changes;

    if (load_library(plan) < 0 || scan_roots(plan) < 0) {
        return -1;
    }

    changes = plan_changes(plan);
    if (changes <= 0) {
        return changes;
    }

    if (prepare_update(plan) < 0 || import_tracks(plan) < 0) {
        return -1;
    }

    link_covers(plan);
    return write_library(plan);
}

int ls_sync(const struct ls_opts *o, void *mem, size_t memsz, struct ls_result *r)
{
    struct import_plan plan = {0};
    int result;

    memset(&ls_state, 0, sizeof(ls_state));
    memset(r, 0, sizeof(*r));
    ls_state.options = o;
    ls_state.result = r;
    ls_state.arena = mem;
    ls_state.capacity = memsz & ~(size_t)7;
    ls_state.source.fd = -1;
    ls_state.rows.fd = -1;
    memcpy(ls_state.id_seed, o->seed, sizeof(ls_state.id_seed));
    ls_state.fat_names =
        o->filesystem != NULL && strlen(o->filesystem) == 5 && !memcmp(o->filesystem, "FAT32", 5);

    ls_state.stage = "allocate arena";
    int was_idle = last_sync_idle(o->root);
    if (!was_idle) {
        ls_log_start();
    }
    ls_diagnostic("Folder Sync filesystem=%s free_heap=%u arena=%u",
                  o->filesystem != NULL ? o->filesystem : "host", o->free_bytes, (unsigned)memsz);

    result = sync_library(&plan);

    if (ls_state.source.fd >= 0) {
        ls_close(ls_state.source.fd);
    }
    if (ls_state.rows.fd >= 0) {
        ls_close(ls_state.rows.fd);
    }
    if (ls_state.rows.data != NULL) {
        ls_remove(ls_state.row_path);
    }

    finish_log(result, r, was_idle);
    return result;
}
