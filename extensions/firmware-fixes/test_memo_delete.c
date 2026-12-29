/* SPDX-License-Identifier: GPL-3.0-only */

/* When the file of a deleted recording goes. */

#undef _FORTIFY_SOURCE
#define _FORTIFY_SOURCE 0 /* rv_libc.h declares memcpy again */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rv_api.h"

#include "fixes/memo_delete.c"

static uint8_t recorder[0x100], memos[0x100];
static _Alignas(8) uint8_t app[App_disk_mode_state + 1];
void *App = app;
#define DISK_MODE app[App_disk_mode_state]
static int next_token, no_timer, starts;
static char deleted[8];
static void (*callback)(void *);

#define OPEN recorder[Recorder_writer + WavWriter_open]

void *Recorder_Get(void) { return recorder; }
void *VoiceMemos_Get(void) { return memos; }
static char current = '-';
void *MicrophoneManager_Get(void) { return memos; }
int MicrophoneManager_GetRecordingPath(void *manager, char *out)
{
    out[0] = current, out[1] = 0;
    return 0;
}
int LegacyPath_InitUtf8(uint16_t volume, const char *path, void *out)
{
    assert(!volume);
    strcpy((char *)out + LegacyPath_text, path);
    return 0;
}
int File_DeleteLegacyPath(void *path)
{
    assert(DISK_MODE == DiskModeState_Idle);
    strncat(deleted, (const char *)path + LegacyPath_text, 1);
    return 0;
}
struct rv_timer *(rv_timer_start)(rv_extension_handle extension, uint32_t ms,
                                  void (*fn)(void *), void *arg)
{
    assert(extension == self && ms && !arg && !callback);
    if (no_timer)
        return NULL;
    starts++;
    callback = fn;
    return (struct rv_timer *)&starts;
}
void(rv_timer_stop)(rv_extension_handle extension, struct rv_timer **running)
{
    assert(extension == self && *running);
    *running = NULL;
    callback = NULL;
}
static uint8_t *path_now;
uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    assert(next == &next_token && a == (uint32_t)(uintptr_t)path_now);
    assert(!b && !c && !d && !e && !f);
    return (uint32_t)File_DeleteLegacyPath(path_now);
}

static void discard(char name)
{
    uint8_t path[LegacyPath_bytes] = {0};
    path[LegacyPath_text] = (uint8_t)name;
    path_now = path;
    memos[VoiceMemos_recording] = 1;
    assert(!on_delete(path, &next_token));
    memos[VoiceMemos_recording] = 0;
}

static void fire(void)
{
    void (*fn)(void *) = callback;
    assert(fn);
    callback = NULL;
    fn(NULL);
}

static int gone(const char *names)
{
    int same = !strcmp(deleted, names);
    deleted[0] = 0;
    return same;
}

int main(void)
{
    DISK_MODE = DiskModeState_Idle;
    memo_delete_start((rv_extension_handle)&next_token);

    /* The writer is done: Apple's delete runs at once. */
    discard('a');
    assert(gone("a") && !callback);

    /* It writes: the file goes after it closed. */
    OPEN = 1;
    discard('b');
    fire();
    fire();
    assert(gone("") && callback);
    OPEN = 0;
    fire();
    assert(gone("b") && !callback && !timer);

    /* The next recording has the writer. */
    OPEN = 1;
    discard('c');
    memos[VoiceMemos_recording] = 1;
    fire();
    assert(gone("c") && !callback);

    /* It has the name of the deleted one. */
    discard('h');
    current = 'h';
    memos[VoiceMemos_recording] = 1;
    fire();
    assert(gone("") && !callback);

    /* The next recording never began. */
    discard('i');
    uint8_t none[LegacyPath_bytes] = {[LegacyPath_text] = 'j'};
    path_now = none;
    assert(!on_delete(none, &next_token) && gone("j") && callback);
    OPEN = 0;
    fire();
    assert(gone("i") && !callback);
    OPEN = 1;

    /* The next recording is deleted before the first file went. */
    discard('d');
    discard('e');
    assert(gone("d") && callback);
    OPEN = 0;
    fire();
    assert(gone("e") && !callback);

    /* A computer took the disk. */
    OPEN = 1;
    discard('f');
    DISK_MODE = DiskModeState_Idle + 1;
    fire();
    assert(gone("") && !callback && !timer);
    DISK_MODE = DiskModeState_Idle;

    /* Without a timer Apple's delete runs. */
    no_timer = 1;
    discard('g');
    assert(gone("g") && !callback);

    puts("PASS: deleted recordings");
    return 0;
}
