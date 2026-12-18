/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "emoji.h"
#include "osos-2.0.5.h"

/* Firmware 2.0.5 MediaListSelection. The primary string property also
 * answers Property_Count through the non-indexed property slot. */
enum {
    List_property_method = 0x64,
    SongTitle = 0x7802,
    SongArtist = 0x7805,
    AlbumTitle = 0x780c,
    AlbumArtist = 0x780e,
    ArtistName = 0x7814,
    PlaylistName = 0x781c,
    WINDOW = 32,
    BATCH = 6
};

/* Only the UI task touches this borrowed selection. Apple can bind the
 * same selection to another library model without destroying it. */
static struct {
    void *model, *reference;
    uint32_t title, detail, start, cursor, limit, end, rows;
    struct rv_timer *timer;
} preload;

static void list_forget(rv_extension_handle owner, void *model)
{
    if (model && model != preload.model)
        return;
    rv_timer_cancel(owner, &preload.timer);
    preload.model = NULL;
}

static void list_string(void *model, uint32_t property, uint32_t row)
{
    /* Call the native getter directly. Its UTF-8 result is shared scratch
     * storage, so consume it before requesting the next field. */
    uintptr_t value = 0;
    if (MediaListSelection_GetIndexedProperty(model, Property_String, property, row,
                                              &value) &&
        value)
        emoji_prefetch((const char *)value);
}

static void list_batch(void *arg)
{
    rv_extension_handle owner = arg;
    preload.timer = NULL;
    void *model = preload.model;
    if (!model ||
        RV_FIELD(model, MediaListSelection_model, void *) != preload.reference ||
        !emoji_enabled())
        return;

    typedef int (*getter)(void *, uint32_t, uint32_t, uintptr_t *);
    uintptr_t rows = 0;
    if (!RV_METHOD(model, List_property_method, getter)(model, Property_Count,
                                                        preload.title, &rows) ||
        !rows || rows > INT32_MAX) {
        preload.model = NULL;
        return;
    }
    if (rows <= WINDOW && preload.start) {
        preload.start = preload.cursor = 0;
        preload.limit = rows;
    }
    preload.rows = rows;
    if (preload.limit > rows)
        preload.limit = rows;
    if (preload.end > rows)
        preload.end = rows;
    for (unsigned n = 0; n < BATCH && preload.cursor < preload.limit; n++) {
        unsigned row = preload.cursor++;
        list_string(model, preload.title, row);
        if (preload.detail)
            list_string(model, preload.detail, row);
    }
    if (preload.cursor < preload.limit) {
        preload.timer = rv_timer_start(owner, 12, 0, list_batch, owner);
        if (!preload.timer)
            preload.model = NULL;
    }
}

static void list_observe(rv_extension_handle owner, void *model, uint32_t property,
                         uint32_t row)
{
    if (!emoji_enabled())
        return;
    void *reference = RV_FIELD(model, MediaListSelection_model, void *);
    if (!reference)
        return;
    if (property == SongArtist || property == AlbumArtist) {
        if (model == preload.model && reference == preload.reference &&
            preload.title == (property == SongArtist ? SongTitle : AlbumTitle))
            preload.detail = property;
        return;
    }
    if (property != SongTitle && property != AlbumTitle && property != ArtistName &&
        property != PlaylistName)
        return;
    int same = model == preload.model && reference == preload.reference &&
               property == preload.title;
    if (same && (!preload.start || row >= preload.start + BATCH) &&
        (row + BATCH < preload.end ||
         (preload.end == preload.rows && row < preload.end)))
        return;

    /* Skip the overlap only if the previous scan actually finished. */
    unsigned start = row > WINDOW / 2 ? row - WINDOW / 2 : 0;
    preload.cursor = start;
    preload.limit = start + WINDOW;
    if (same && !preload.timer) {
        if (start > preload.start && start < preload.end)
            preload.cursor = preload.end;
        else if (start < preload.start && preload.limit > preload.start)
            preload.limit = preload.start;
    }
    list_forget(owner, NULL);
    preload.model = model;
    preload.reference = reference;
    preload.title = property;
    if (!same)
        preload.detail = 0;
    preload.start = start;
    preload.end = preload.start + WINDOW;
    preload.rows = 0;
    preload.timer = rv_timer_start(owner, 1, 0, list_batch, owner);
    if (!preload.timer)
        preload.model = NULL;
}
