/* SPDX-License-Identifier: GPL-3.0-only */
/* The import, in a module of its own: the core loads it before the music
 * library loads and unloads it afterwards. */
#include "codec.h"
#include "libsync.h"
#include "port.h"
#include "progress.h"
#include "rv_libc.h"
#include "rv_system.h"

rv_extension_handle sync_self;
static const struct sync_progress *view;

static void show(rv_text_id text) { view->status(rv_text(sync_self, text)); }

void ls_status(enum ls_progress now)
{
    static const rv_text_id texts[] = {
        [LS_SCANNING_MUSIC] = RV_TEXT(progress, scanning_music),
        [LS_SCANNING_SHOWS] = RV_TEXT(progress, scanning_shows),
        [LS_CHECKING_MOVES] = RV_TEXT(progress, checking_moves),
        [LS_PREPARING_ARTWORK] = RV_TEXT(progress, preparing_artwork),
        [LS_SAVING_ARTWORK] = RV_TEXT(progress, saving_artwork),
        [LS_WRITING_LIBRARY] = RV_TEXT(progress, writing_library),
    };
    show(texts[now]);
}

static const rv_text_id errors[] = {
    [LS_FAILED] = RV_TEXT(error, failed),
    [LS_NO_MEMORY] = RV_TEXT(error, no_memory),
    [LS_NO_MUSIC] = RV_TEXT(error, no_music),
    [LS_OTHER_IPOD] = RV_TEXT(error, other_ipod),
    [LS_STOPPED] = RV_TEXT(error, stopped),
};

static void progress(int count, int maximum) { view->count(count, maximum, 0); }
static void art_progress(int count, int maximum) { view->count(count, maximum, 1); }

static int probe(const char *path, uint32_t *rate, uint64_t *frames)
{
    char name[258];
    while (*path == '/') path++;
    if (strlen(path) >= sizeof name) return 0;
    for (size_t i = 0; ; i++) {
        name[i] = path[i] == '/' ? '\\' : path[i];
        if (!path[i]) break;
    }
    struct codec_format format;
    if (!RV_OPTIONAL(codec_probe, 0, name, &format))
        return RV_OPTIONAL(codec_probe, 0, name, NULL) ? 0 : -1;
    *rate = format.rate;
    *frames = format.frames;
    return 1;
}

static void import_library(void)
{
    if (!sync_mount()) {
        show(RV_TEXT(error, failed));
        rv_log_error(sync_self, "Disk unavailable");
        return;
    }
    ls_status(LS_SCANNING_MUSIC);
    const uint8_t *info = ((const uint8_t *(*)(void))ADDR_Platform_GetImportedSysInfo)();
    if (!info) {
        show(RV_TEXT(error, failed));
        rv_log_error(sync_self, "Missing device information");
        return;
    }

    /* Leave room for the filesystem, framers and UI even on fragmented heaps. */
    const uint32_t mb = 1u << 20;
    unsigned free_bytes = rv_heap_free_bytes();
    unsigned free_mb = free_bytes / mb;
    unsigned size = free_mb > 3 ? free_mb - 3 : 0;
    void *arena = NULL;
    while (size >= 3 && !(arena = rv_alloc(sync_self, size * mb))) size--;
    if (!arena) size = 0;
    struct ls_opts options = {.root = "", .filesystem = sync_filesystem(),
                              .free_bytes = free_bytes, .now = sync_time(), .probe = probe,
                              .progress = progress, .art_progress = art_progress,
                              .stop = rv_media_library_step_stop};
    uint32_t seed = rv_clock_us() ^ options.now;
    for (int i = 0; i < 8; i++) {
        options.fwid[i] = info[ImportedSysInfo_firewire_guid + 7 - i];
        options.seed[i] = (seed >> (8 * (i & 3))) ^ options.fwid[i] ^ (i * 91);
    }
    struct ls_result result;
    int rc = ls_sync(&options, arena, size * mb, &result);
    if (arena) rv_free(sync_self, arena);
    rv_log_info(sync_self, "iTunesDB %u bytes, free %u MiB, arena %u MiB",
                (unsigned)result.db_bytes, free_mb, size);
    if (result.wrote && sync_flush()) {
        show(RV_TEXT(error, library_not_saved));
        rv_log_error(sync_self, "Library flush failed");
        return;
    }
    if (rc < 0) {
        sync_flush();   /* what the failed install put back */
        progress(0, 0);
        show(errors[result.error]);
        rv_log_error(sync_self, "%s", result.msg);
        return;
    }

    rv_log_info(sync_self, "%d added, %d updated, %d moved, %d removed, %d skipped",
                result.added, result.updated, result.renamed, result.removed, result.skipped);

    if (result.art_error) {
        rv_log_warn(sync_self, "%s", result.art_error);
        show(RV_TEXT(result, artwork_incomplete));
        return;
    }

    unsigned added = result.added;
    char summary[96];
    if ((result.deferred_playlists || result.unmatched || result.unmatched_desktop) &&
        result.logged)
        rv_format(summary, sizeof summary, rv_text(sync_self, RV_TEXT(result, added_see_log)), added);
    else if (result.skipped)
        rv_format(summary, sizeof summary, rv_text(sync_self, RV_TEXT(result, added_skipped)), added,
                  (unsigned)result.skipped);
    else if (added)
        rv_format(summary, sizeof summary, rv_text(sync_self, RV_TEXT(result, added)), added);
    else if (result.removed || result.renamed)
        rv_format(summary, sizeof summary, rv_text(sync_self, RV_TEXT(result, moved_removed)),
                  (unsigned)result.renamed, (unsigned)result.removed);
    else {
        show(result.wrote ? RV_TEXT(result, updated) : RV_TEXT(result, up_to_date));
        return;
    }
    view->status(summary);
}

static void run(enum rv_library_load reason)
{
    (void)reason;
    import_library();
}

static const struct rv_library_work work = {run};

static const struct rv_descriptor module = {
    .size = sizeof module,
    .service = &work,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    sync_self = handle;
    view = rv_module_service(handle, 0);
    return &module;
}
