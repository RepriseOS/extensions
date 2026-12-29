/* SPDX-License-Identifier: GPL-3.0-only */

/* VoiceMemos_DiscardRecording stops the recorder and deletes the file at once. The writer
 * task can still have the file open then. A FAT disk refuses the delete, the result is
 * ignored, and the memo is back after the next library load. An HFS+ disk deletes it while
 * the writer goes on. The delete waits here until the writer closed the file. */

#include "../fix.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_system.h"

enum { CLOSED_CHECK_MS = 100 };

static rv_extension_handle self;
static uint8_t waiting[LegacyPath_bytes] __attribute__((aligned(4)));
static struct rv_timer *timer;

static int recording(void)
{
    const uint8_t *memos = VoiceMemos_Get();
    return memos && RV_FIELD(memos, VoiceMemos_recording, uint8_t);
}

static int file_open(void)
{
    return RV_FIELD((const uint8_t *)Recorder_Get() + Recorder_writer, WavWriter_open,
                    volatile uint8_t);
}

/* A file is named after the second its recording began, and the next one can have the same
 * name. */
static int recorded_again(void)
{
    char name[LegacyPath_bytes - LegacyPath_text];
    uint8_t path[LegacyPath_bytes] __attribute__((aligned(4)));
    MicrophoneManager_GetRecordingPath(MicrophoneManager_Get(), name);
    return !LegacyPath_InitUtf8(0, name, path) &&
           !strcmp((const char *)path + LegacyPath_text,
                   (const char *)waiting + LegacyPath_text);
}

static void check(void *arg)
{
    (void)arg;
    timer = NULL;
    /* A computer has the disk. The memo stays, as without the fix. */
    if (rv_disk_mode_active())
        return;
    /* One writer serves all recordings: it closed this file before the next one began. */
    if (file_open() && !recording())
        timer = rv_timer_start(self, CLOSED_CHECK_MS, check, NULL);
    else if (!recording() || !recorded_again())
        File_DeleteLegacyPath(waiting);
}

/* On the UI task. VoiceMemos_recording is still 1 of the recording that ends. It is 0 of
 * one that never began. That one has no file, and an older file goes on waiting. */
static int on_delete(void *path, const void *next)
{
    if (!recording())
        return (int)rv_hook_next(next, (uint32_t)path, 0, 0, 0, 0, 0);
    if (timer) {
        /* The file from before this recording. */
        rv_timer_stop(self, &timer);
        File_DeleteLegacyPath(waiting);
    }
    if (file_open()) {
        memcpy(waiting, path, sizeof waiting);
        timer = rv_timer_start(self, CLOSED_CHECK_MS, check, NULL);
        if (timer)
            return 0;
    }
    return (int)rv_hook_next(next, (uint32_t)path, 0, 0, 0, 0, 0);
}

void memo_delete_start(rv_extension_handle handle)
{
    self = handle;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_VoiceMemos_DiscardRecording_DeleteFile_call, on_delete),
};

const struct fix memo_delete = FIX(hooks);
