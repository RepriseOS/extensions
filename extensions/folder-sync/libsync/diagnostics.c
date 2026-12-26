/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

void dir_failure(const char *path)
{
#if defined(__arm__)
    int code;
    const char *reason = sync_dir_error(&code);

    if (code) {
        ls_diagnostic("directory %s | %s code=%d", path, reason, code);
    } else {
        ls_diagnostic("directory %s | %s", path, reason);
    }
#else
    ls_diagnostic("directory unavailable or unreadable %s", path);
#endif
}

#define IDLE_MARK "/Reprise/Data/Extensions/folder-sync/last-sync-idle"

int last_sync_idle(const char *root)
{
    if (!ls_path(ls_state.relative_path, sizeof ls_state.relative_path, root, IDLE_MARK)) {
        return 0;
    }
    int fd = ls_open_r(ls_state.relative_path);
    if (fd < 0) {
        return 0;
    }
    ls_close(fd);
    return 1;
}

static void mark_idle(const char *root, int idle)
{
    static const char *const folders[] = {"/Reprise", "/Reprise/Data", "/Reprise/Data/Extensions",
                                          "/Reprise/Data/Extensions/folder-sync"};
    if (!idle) {
        if (ls_path(ls_state.relative_path, sizeof ls_state.relative_path, root, IDLE_MARK)) {
            ls_remove(ls_state.relative_path);
        }
        return;
    }
    for (unsigned i = 0; i < sizeof folders / sizeof *folders; i++) {
        if (!ls_path(ls_state.relative_path, sizeof ls_state.relative_path, root, folders[i]) ||
            !ls_ensure_directory(ls_state.relative_path)) {
            return;
        }
    }
    if (!ls_path(ls_state.relative_path, sizeof ls_state.relative_path, root, IDLE_MARK)) {
        return;
    }
    int fd = ls_open_w(ls_state.relative_path);
    if (fd >= 0) {
        ls_close(fd);
    }
}

void finish_log(int result, struct ls_result *r, int was_idle)
{
    int idle = !result && !r->wrote && !r->skipped && !r->art_error && !r->deferred_playlists &&
               !r->unmatched && !r->unmatched_desktop;

    if (r->art_error != NULL) {
        ls_diagnostic("artwork %s", r->art_error);
    }
    if (result) {
        ls_diagnostic("error stage=%s | %s", ls_state.stage, r->msg);
    }

    ls_diagnostic("folder_playlists=%d unmatched_entries=%d unmarked_absent=%d no_album=%d",
                  r->folder_playlists, r->unmatched, r->unmatched_desktop, r->noalbum);
    ls_diagnostic("arena_peak=%u failed_request=%u input_db=%u staged_bytes=%u", (unsigned)ls_state.peak,
                  (unsigned)ls_state.failed_request, r->db_bytes, ls_state.rows.size);
    ls_diagnostic("result=%d wrote=%d verified=%d music=%d videos=%d tracks=%d playlists=%d "
                  "deferred_playlists=%d kept=%d added=%d updated=%d moved=%d removed=%d skipped=%d idle=%d",
                  result, r->wrote, r->verified, r->audio, r->videos, r->tracks, r->playlists,
                  r->deferred_playlists, r->kept, r->added, r->updated, r->renamed, r->removed, r->skipped,
                  idle);
    r->logged = ls_log_flush();
    if (idle != was_idle) {
        mark_idle(ls_state.options->root, idle);
    }
}
