/* SPDX-License-Identifier: GPL-3.0-only */
#include "state.h"

static const char place_file[] = "place.bin";
static const char queue_file[] = "queue.bin"; /* the IDs alone */

/* The whole small file. It keeps its size, so a save changes one sector and no
 * folder. */
struct place {
    uint32_t magic, count, place, position, shuffle;
    uint32_t ids; /* the check of the other file's */
    uint32_t check;
};

enum { MAGIC = 0x4c505352 /* "RSPL" */, MOST_SONGS = 1 << 20 };

static uint32_t ids_there; /* the check of those in the larger file, 0 if unknown */
static uint8_t place_there;

/* FNV-1a, but never 0. */
static uint32_t check(const void *data, uint32_t bytes)
{
    const uint8_t *next = data, *end = next + bytes;
    uint32_t sum = 2166136261u;
    while (next < end)
        sum = (sum ^ *next++) * 16777619u;
    return sum ? sum : 1;
}

static int write(const char *name, const void *data, uint32_t bytes)
{
    struct rv_file *file;
    if (rv_file_open(self, name, RV_FILE_WRITE, &file) != RV_OK)
        return 0;
    int done = rv_file_write(self, file, data, bytes) == RV_OK;
    rv_file_close(self, file);
    return done;
}

static int read(const char *name, void *data, uint32_t bytes)
{
    struct rv_file *file;
    uint32_t got = 0;
    if (rv_file_open(self, name, RV_FILE_READ, &file) != RV_OK)
        return 0;
    int done = rv_file_read(self, file, data, bytes, &got) == RV_OK && got == bytes;
    rv_file_close(self, file);
    return done;
}

void state_write(const struct queue *queue)
{
    uint32_t bytes = queue->count * sizeof *queue->ids;
    uint32_t ids = check(queue->ids, bytes);
    if (ids != ids_there)
        ids_there = write(queue_file, queue->ids, bytes) ? ids : 0;
    struct place place = {
        MAGIC, queue->count, queue->place, queue->position, queue->shuffle, ids, 0};
    place.check = check(&place, sizeof place - sizeof place.check);
    place_there |= write(place_file, &place, sizeof place);
}

struct queue *state_read(void)
{
    struct place place;
    if (!read(place_file, &place, sizeof place) || place.magic != MAGIC ||
        place.check != check(&place, sizeof place - sizeof place.check) ||
        place.count > MOST_SONGS || place.place >= place.count)
        return NULL;
    place_there = 1;
    uint32_t bytes = place.count * sizeof(uint64_t);
    struct queue *queue = rv_alloc(self, sizeof *queue + bytes);
    if (!queue)
        return NULL;
    if (!read(queue_file, queue->ids, bytes) || check(queue->ids, bytes) != place.ids) {
        rv_free(self, queue);
        return NULL;
    }
    ids_there = place.ids;
    queue->count = place.count;
    queue->place = place.place;
    queue->position = place.position;
    queue->playing = 0;
    queue->shuffle = (uint8_t)place.shuffle;
    return queue;
}

void state_forget(void)
{
    static const struct place none;
    if (place_there && write(place_file, &none, sizeof none))
        place_there = 0;
}

int state_is_there(void)
{
    return place_there;
}
