/* SPDX-License-Identifier: GPL-3.0-only */

/* The rows of Up Next over the player library (rv_player.h). */

#include "queue.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_player.h"

/* The entry the context menu opened on, 0 for none. */
static uint32_t noted;

/* 0 also for a list that cannot be edited: it has no rows here. */
static int state_of(struct rv_player_state *state)
{
    state->size = sizeof *state;
    return rv_player_get(state) == RV_OK && state->editable;
}

static uint32_t rows_of(const struct rv_player_state *state)
{
    return state->count - (uint32_t)(state->index + 1);
}

/* The place of `row` in the queue. */
static int place_of(uint32_t row, struct rv_player_state *state, uint32_t *place)
{
    if (!state_of(state) || row >= rows_of(state))
        return 0;
    *place = (uint32_t)(state->index + 1) + row;
    return 1;
}

int queue_editable(void)
{
    struct rv_player_state state;
    return state_of(&state);
}

/* With no track, an added song starts a queue. */
int queue_can_add(void)
{
    struct rv_player_state state = {.size = sizeof state};
    return rv_player_get(&state) == RV_OK && (state.index < 0 || state.editable);
}

uint32_t queue_rows(void)
{
    struct rv_player_state state;
    return state_of(&state) ? rows_of(&state) : 0;
}

int queue_changed(void)
{
    static struct rv_player_state last;
    struct rv_player_state state;
    if (!state_of(&state))
        state = (struct rv_player_state){.index = -1};
    int changed = state.generation != last.generation || state.index != last.index ||
                  state.count != last.count;
    last = state;
    return changed;
}

void queue_text(uint32_t row, int artist, char *out, uint32_t capacity)
{
    struct rv_player_state state;
    uint32_t place;
    if (!capacity)
        return;
    out[0] = 0;
    if (!place_of(row, &state, &place))
        return;
    _Alignas(uint32_t) uint8_t storage[MediaItem_bytes], text[NativeString_bytes];
    struct MediaItem *item = (struct MediaItem *)storage;
    if (rv_player_item((int32_t)place, item) == RV_OK) {
        struct NativeString *string = (struct NativeString *)text;
        rv_copy_utf8(out, capacity,
                     rv_media_item_text(item,
                                        artist ? MediaItem_artist_method
                                               : MediaItem_title_method,
                                        string));
        NativeString_Destroy(string);
    }
    MediaItem_Destroy(item);
}

void queue_play(uint32_t row)
{
    struct rv_player_state state;
    uint32_t place;
    if (!place_of(row, &state, &place))
        return;
    /* The songs up to the chosen one leave. Without the playing song in the queue,
     * the next one that stays starts. */
    uint32_t first = state.index < 0 ? 0 : (uint32_t)state.index;
    if (place > first &&
        rv_queue_remove(self, first, place - first, state.generation) != RV_OK)
        return;
    (void)!rv_player_playing_set(self, 1);
}

int queue_capture(int32_t row)
{
    struct rv_player_state state;
    struct rv_queue_entry entry = {.size = sizeof entry};
    uint32_t place;
    noted = 0;
    if (row >= 0 && place_of((uint32_t)row, &state, &place) &&
        rv_queue_entry_get(place, &entry) == RV_OK)
        noted = entry.id;
    return noted != 0;
}

/* The noted entry's place, while it still waits. */
static int find(struct rv_player_state *state, uint32_t *place, uint32_t *generation)
{
    return noted && rv_queue_index_of(noted, place, generation) == RV_OK &&
           state_of(state) && (int32_t)*place > state->index;
}

void *queue_record(void)
{
    struct rv_player_state state;
    uint32_t place, generation;
    if (!find(&state, &place, &generation))
        return NULL;
    _Alignas(uint32_t) uint8_t storage[MediaItem_bytes];
    struct MediaItem *item = (struct MediaItem *)storage;
    void *record = NULL;
    if (rv_player_item((int32_t)place, item) == RV_OK)
        record = RV_FIELD(item, MediaItem_record, void *);
    MediaItem_Destroy(item);
    return record;
}

void queue_move(enum queue_step step)
{
    struct rv_player_state state;
    uint32_t place, generation;
    if (!find(&state, &place, &generation))
        return;
    uint32_t first = (uint32_t)(state.index + 1), last = state.count - 1;
    uint32_t to = step == QUEUE_TOP                    ? RV_QUEUE_NEXT
                  : step == QUEUE_BOTTOM               ? RV_QUEUE_END
                  : step == QUEUE_UP && place > first  ? place - 1
                  : step == QUEUE_DOWN && place < last ? place + 1
                                                       : place;
    (void)!rv_queue_move(self, place, to, generation);
}

void queue_remove(void)
{
    struct rv_player_state state;
    uint32_t place, generation;
    if (find(&state, &place, &generation))
        (void)!rv_queue_remove(self, place, 1, generation);
}
