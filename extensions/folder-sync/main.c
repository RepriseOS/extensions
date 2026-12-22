/* SPDX-License-Identifier: GPL-3.0-only */
#include "codec.h"
#include "libsync.h"
#include "port.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_ui.h"
#include "../shared/glyphs.h"

rv_extension_handle sync_self;
static volatile enum ls_request requested;
static volatile uint32_t parsed, total;
static volatile int artwork;
static char status[96];

static struct rv_timer *timer;
static uint32_t last_idle_reset;

static void refresh(void *arg)
{
    (void)arg;
    /* A Charging screen pushed over the reload can leave a stale navigation
     * stack. Defer idle only while importing, without restarting the backlight. */
    uint32_t now = Clock_GetMicroseconds();
    uint8_t *power = PowerController_Instance;
    if (power && (!last_idle_reset || now - last_idle_reset >= 30000000u)) {
        void *idle = power + PowerController_idle_timer;
        if (Timer_IsRunning(idle)) Timer_Start(idle);
        last_idle_reset = now;
    }
    rv_ui_refresh(sync_self, "import");
}

static void opened(const struct rv_context *ctx)
{
    last_idle_reset = 0;
    timer = rv_timer_start(ctx->self, 250, 1, refresh, NULL);
}

static void closed(const struct rv_context *ctx)
{
    rv_timer_cancel(ctx->self, &timer);
}

static void set_progress(int count, int maximum, int is_artwork)
{
    uint32_t irq = rv_irq_save();
    parsed = count;
    total = maximum;
    artwork = is_artwork;
    rv_irq_restore(irq);
}

static void progress(int count, int maximum) { set_progress(count, maximum, 0); }
static void art_progress(int count, int maximum) { set_progress(count, maximum, 1); }

void ls_status(const char *text)
{
    uint32_t irq = rv_irq_save();
    if (artwork) {
        artwork = 0;
        parsed = total;
    }
    rv_copy_utf8(status, sizeof status, text);
    rv_irq_restore(irq);
}

static const char *message(const struct rv_context *ctx)
{
    (void)ctx;
    static char line[96];
    uint32_t irq = rv_irq_save();
    unsigned count = parsed, maximum = total;
    int is_artwork = artwork;
    memcpy(line, status, sizeof line);
    rv_irq_restore(irq);
    if (is_artwork)
        rv_format(line, sizeof line, "Artwork %u / %u", count, maximum);
    else if (maximum && count < maximum)
        rv_format(line, sizeof line, "%u / %u songs parsed", count, maximum);
    return line;
}

static void bar(const struct rv_context *ctx, uint32_t *value, uint32_t *maximum)
{
    (void)ctx;
    uint32_t irq = rv_irq_save();
    *value = parsed;
    *maximum = total;
    rv_irq_restore(irq);
}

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

static void import_library(enum ls_request request)
{
    if (!sync_mount()) {
        ls_status("Disk unavailable");
        return;
    }
    if (ls_skip_for_reboot(request, "")) {
        ls_status("Restart requested");
        return;
    }

    ls_status("Scanning folders");
    const uint8_t *info = ((const uint8_t *(*)(void))ADDR_Platform_GetImportedSysInfo)();
    if (!info) {
        ls_status("Missing device information");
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
                              .progress = progress, .art_progress = art_progress};
    uint32_t seed = Clock_GetMicroseconds() ^ options.now;
    for (int i = 0; i < 8; i++) {
        options.fwid[i] = info[0x38 + 7 - i];
        options.seed[i] = (seed >> (8 * (i & 3))) ^ options.fwid[i] ^ (i * 91);
    }
    struct ls_result result;
    int rc = ls_sync(&options, arena, size * mb, &result);
    if (rc < 0 && result.badsig) {
        for (int i = 0; i < 8; i++) options.fwid[i] = info[0x38 + i];
        options.retry = 1;
        rc = ls_sync(&options, arena, size * mb, &result);
    }
    if (arena) rv_free(sync_self, arena);
    rv_log_info(sync_self, "iTunesDB %u bytes, free %u MiB, arena %u MiB",
                (unsigned)result.db_bytes, free_mb, size);
    if (result.wrote && sync_flush()) {
        ls_status("Library flush failed");
        rv_log_error(sync_self, "%s", status);
        return;
    }
    if (rc < 0) {
        progress(0, 0);
        ls_status(result.msg);
        rv_log_error(sync_self, "%s", status);
        return;
    }

    rv_log_info(sync_self, "%d added, %d updated, %d moved, %d removed, %d skipped",
                result.added, result.updated, result.renamed, result.removed, result.skipped);

    if (result.art_error) {
        rv_log_warn(sync_self, "%s", result.art_error);
        ls_status(result.art_error);
        return;
    }

    char summary[96];
    if ((result.deferred_playlists || result.unmatched || result.unmatched_desktop) &&
        result.logged) {
        rv_format(summary, sizeof summary, "%d added, see Reprise/Logs", result.added);
    } else if (result.skipped) {
        rv_format(summary, sizeof summary, "%d added, %d skipped", result.added, result.skipped);
    } else if (result.removed || result.renamed) {
        rv_format(summary, sizeof summary, "%d moved, %d removed", result.renamed, result.removed);
    } else if (result.added) {
        rv_format(summary, sizeof summary, "%d added", result.added);
    } else {
        rv_copy_utf8(summary, sizeof summary, result.wrote ? "Library updated" : "Library up to date");
    }
    ls_status(summary);
}

/* Software reloads call App_PrepareDiskMode directly, bypassing this call. */
static uint32_t handover(uint32_t app, const void *next)
{
    requested = LS_EJECT;
    return rv_hook_next(next, app, 0, 0, 0, 0, 0);
}

static void manual(const struct rv_context *ctx)
{
    requested = LS_MANUAL;
    if (rv_media_library_reload(ctx->self) != RV_OK) requested = LS_IDLE;
}

static uint32_t loading(const void *next)
{
    uint32_t rc = rv_hook_next(next, 0, 0, 0, 0, 0, 0);
    if (requested != LS_IDLE) {
        progress(0, 0);
        ls_status("");
        rv_ui_push(sync_self, "import", NULL);
    }
    return rc;
}

static uint32_t load_music(uint32_t task, const void *next)
{
    enum ls_request request = requested;
    if (request != LS_IDLE) {
        requested = LS_IDLE;
        import_library(request);
        rv_log_flush(sync_self);
    }
    return rv_hook_next(next, task, 0, 0, 0, 0, 0);
}

/* USB closes the fonts before the post-eject progress screen is drawn.
 * Only permanent glyphs survive, including those for dynamic counts. */
static void add_sync_glyphs(void *set)
{
    BitSet_AddUtf8(set, rv_text(sync_self, RV_TEXT_MANIFEST_NAME));
    BitSet_AddUtf8(set, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 /.,'()-:");
}

static uint32_t preload_sync_text(uint32_t preloader, uint32_t kind, uint32_t incremental,
                                  const void *next)
{
    if (kind == GlyphStrikeKind_Permanent)
        preload_glyphs((void *)preloader, incremental, NULL, add_sync_glyphs);
    return rv_hook_next(next, preloader, kind, incremental, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_RAW_SITE(2), handover),
    RV_HOOK_FILTER(RV_RAW_SITE(0), loading),
    RV_HOOK_FILTER(RV_RAW_SITE(1), load_music),
    RV_HOOK_FILTER(RV_RAW_SITE(3), preload_sync_text),
    RV_HOOK_FILTER(RV_RAW_SITE(4), sync_fat_lfn_continue),
};

static const struct rv_screen screens[] = {
    RV_SCREEN_PROGRESS("import", RV_TEXT_MANIFEST_NAME, 0, 0, bar, .progress.message_text = message,
                       .opened = opened, .closed = closed),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_ABOUT,
                  RV_ROW_ACTION(RV_TEXT_MANIFEST_NAME, manual),
                  .pane = RV_PANE(.caption = RV_TEXT_MANIFEST_DESCRIPTION,
                                  .bitmap = RV_BITMAP("settings-folder-sync"))),
};

static const struct rv_setting settings[] = {
    RV_SETTING_LOGGING(1),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    sync_self = handle;
    return &extension;
}
