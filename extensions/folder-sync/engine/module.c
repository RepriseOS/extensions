// SPDX-License-Identifier: GPL-3.0-only
/* The import module: loaded for an import only. */
#include "../../shared/fill_text.h"
#include "files.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_system.h"
#include "service.h"
#include "song.h"
#include "sync.h"

enum { LINE = 32, LOGGED_CHANGES = 50 };

static rv_extension_handle self;
static const struct sync_service *ui;
static struct tags_work work;
static uint32_t held, peak, changes;

/* The disk reads straight into whole cache lines. */
static void *get(void *handle, uint32_t bytes)
{
    (void)handle;
    unsigned char *block = rv_alloc(self, bytes + 2 * LINE);
    if (!block) {
        return NULL;
    }
    uint32_t *p = (void *)(((uintptr_t)block + 2 * LINE - 1) & ~(uintptr_t)(LINE - 1));
    p[-1] = (uint32_t)block;
    p[-2] = bytes;
    held += bytes;
    peak = held > peak ? held : peak;
    return p;
}

static void release(void *handle, void *memory)
{
    (void)handle;
    uint32_t *p = memory;
    held -= p[-2];
    rv_free(self, (void *)p[-1]);
}

static enum tags_result song(void *handle, const char *path, struct tags *out, song_visit visit,
                             void *context)
{
    (void)handle;
    char full[257] = "/";
    rv_copy_utf8(full + 1, sizeof full - 1, path);
    return song_read(self, full, &work, out, visit, context);
}

static int picture(void *handle, const char *path, song_visit visit, void *context)
{
    (void)handle;
    char full[257] = "/";
    rv_copy_utf8(full + 1, sizeof full - 1, path);
    return song_picture(self, full, &work, visit, context);
}

static int step(void *handle, uint32_t done, uint32_t songs)
{
    (void)handle;
    if (songs) {
        ui->count(done, songs);
    }
    return rv_media_library_step_stop();
}

static void saving(void *handle)
{
    (void)handle;
    ui->status(rv_text(self, RV_TEXT(progress, writing_library)));
}

static void note(void *handle, enum sync_note kind, const char *path, const char *why)
{
    (void)handle;
    if (kind == NOTE_CHANGED && changes++ >= LOGGED_CHANGES) {
        return; /* the log is small and has the totals */
    }
    enum rv_log_level level = kind == NOTE_CHANGED   ? RV_LOG_DEBUG
                              : kind == NOTE_IGNORED ? RV_LOG_INFO
                                                     : RV_LOG_WARN;
    rv_log_write(self, level, "%s | /%s", why, path);
}

static void put_number(char *out, uint32_t capacity, const char *text, uint32_t value)
{
    char number[11];
    rv_format(number, sizeof number, "%lu", value);
    fill_text(out, capacity, text, number);
}

static void two(char *out, uint32_t capacity, const char *text, uint32_t a, uint32_t b)
{
    char first[96];
    put_number(first, sizeof first, text, a);
    put_number(out, capacity, first, b);
}

static const char *problem(uint32_t kind)
{
    switch (kind) {
    case PROBLEM_MEMORY:
        return rv_text(self, RV_TEXT(error, no_memory));
    case PROBLEM_NO_MUSIC:
        return rv_text(self, RV_TEXT(error, no_music));
    case PROBLEM_OTHER_IPOD:
        return rv_text(self, RV_TEXT(error, other_ipod));
    case PROBLEM_NOT_SAVED:
        return rv_text(self, RV_TEXT(error, library_not_saved));
    default:
        return rv_text(self, RV_TEXT(error, failed));
    }
}

static void result(const struct sync_counts *c, enum sync_result r)
{
    char line[96];
    if (r != SYNC_DONE) {
        ui->status(r == SYNC_STOPPED ? rv_text(self, RV_TEXT(error, stopped)) : problem(c->problem));
        return;
    }
    if (c->added && c->skipped) {
        two(line, sizeof line, rv_text(self, RV_TEXT(result, added_skipped)), c->added, c->skipped);
    } else if (c->added) {
        put_number(line, sizeof line,
                   rv_text(self, c->again ? RV_TEXT(result, added_see_log) : RV_TEXT(result, added)),
                   c->added);
    } else if (c->bare) {
        rv_copy_utf8(line, sizeof line, rv_text(self, RV_TEXT(result, artwork_incomplete)));
    } else if (c->moved || c->removed) {
        two(line, sizeof line, rv_text(self, RV_TEXT(result, moved_removed)), c->moved, c->removed);
    } else {
        rv_copy_utf8(line, sizeof line,
                     rv_text(self, c->wrote ? RV_TEXT(result, updated) : RV_TEXT(result, up_to_date)));
    }
    ui->status(line);
}

static void run(enum rv_library_load reason)
{
    (void)reason;
    ui = rv_module_service(self, 0);
    if (!ui) {
        return;
    }
    if (*ui->state == FOLDERS_SAME) { /* a manual sync */
        ui->status(rv_text(self, RV_TEXT(result, up_to_date)));
        return;
    }
    ui->status(rv_text(self, RV_TEXT(progress, scanning_music)));
    uint32_t start = rv_clock_us();
    struct sync_counts c = {.why = "the disk cannot be read"};
    enum sync_result r = SYNC_FAILED;
    struct tree_reader reader;
    void *volume = ui->folders->memory ? folders_open(self, &reader) : NULL;
    rv_log_start(self);
    if (volume) {
        _Alignas(8) unsigned char now[32];
        RTC_ReadDateTime((struct DateTime *)now);
        struct sync_host host = {NULL, get, release, song, picture, step, saving, note};
        struct sync_input in = {&ui->folders->tree, &reader, Platform_GetFireWireGuidBytes(),
                                DateTime_ToHfsSeconds(now, 0), start};
        r = sync_run(&host, &in, &c);
        if (r == SYNC_DONE && !c.again) {
            folders_commit(self, ui->watch, ui->rules, ui->folders, c.wrote ? &reader : NULL);
        }
        folders_close(self, volume);
    }
    folders_free(self, ui->folders);
    result(&c, r);
    rv_log_info(self,
                "songs=%lu added=%lu updated=%lu moved=%lu removed=%lu skipped=%lu covers=%lu playlists=%lu "
                "other=%lu "
                "wrote=%d ms=%lu peak=%lu %s",
                c.songs, c.added, c.updated, c.moved, c.removed, c.skipped, c.covers, c.lists, c.foreign,
                c.wrote, (rv_clock_us() - start) / 1000, peak, r == SYNC_FAILED ? c.why : "");
    rv_log_flush(self);
}

static const struct rv_library_work service = {run};
static const struct rv_descriptor descriptor = {.size = sizeof descriptor, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &descriptor;
}
