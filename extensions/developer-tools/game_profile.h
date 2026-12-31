/* SPDX-License-Identifier: GPL-3.0-only */

/* The game task publishes the latest section and the most recent VM yield.
 * No allocation or formatting in the probe. The UI task skips a snapshot
 * interrupted by a write instead of waiting for the game. */
#ifdef RV_HAS_GAME_PROBE
enum { GROUP_ROWS = 32, SECTIONS = 16, LABEL_BYTES = 24 };

struct game_row {
    uint32_t function, offset, units;
    int16_t native;
    uint8_t section, location;
};

struct profile_history {
    struct game_row *groups[MAX_SAMPLES / GROUP_ROWS];
    char names[SECTIONS][LABEL_BYTES];
    unsigned count;
};
static struct profile_history *history_game;

static volatile struct {
    uint32_t sequence, named, located;
    char name[LABEL_BYTES];
    uint32_t units, function, offset;
    int32_t native;
} pending_game;

static uint32_t seen_name, seen_location;

static int game_probe(const char *name, uint32_t units, uint32_t function,
                      uint32_t offset, int32_t native)
{
    if (!name && function == UINT32_MAX)
        return 1;
    pending_game.sequence++;
    if (name && !*name) {
        pending_game.named = pending_game.located = 0;
    } else if (name) {
        unsigned i = 0;
        for (; i < LABEL_BYTES - 1 && name[i]; i++) {
            unsigned char c = name[i];
            pending_game.name[i] =
                c >= 32 && c <= 126 && c != '"' && c != '\\' ? c : '_';
        }
        pending_game.name[i] = 0;
        pending_game.units = units;
        pending_game.named = pending_game.sequence;
    } else {
        pending_game.function = function;
        pending_game.offset = offset;
        pending_game.native = native;
        pending_game.located = pending_game.sequence;
    }
    pending_game.sequence++;
    return 1;
}

static void profile_enable(int enabled)
{
    rv_game_probe volatile *slot = RV_OPTIONAL(rv_debug_game_slot, NULL);
    if (!slot)
        return;
    if (!enabled) {
        if (*slot == game_probe)
            *slot = NULL;
        return;
    }
    seen_name = pending_game.named;
    seen_location = pending_game.located;
    if (!*slot)
        *slot = game_probe;
}

/* Reuse the storage across recordings. A USB reader may still hold a page
 * from the previous generation when a new capture starts. */
static void profile_reset(void)
{
    if (history_game) {
        history_game->count = 0;
        for (unsigned i = 0; i < RV_COUNT(history_game->groups); i++)
            if (history_game->groups[i])
                memset(history_game->groups[i], 0,
                       GROUP_ROWS * sizeof(struct game_row));
    }
}

static void profile_sample(unsigned index)
{
    unsigned sequence = pending_game.sequence;
    if (sequence & 1)
        return;
    unsigned named = pending_game.named, located = pending_game.located;
    int section = named && named != seen_name;
    int location = located && located != seen_location;
    if (!section && !location)
        return;
    char name[LABEL_BYTES];
    for (unsigned i = 0; i < sizeof name; i++)
        name[i] = pending_game.name[i];
    struct game_row row = {.function = pending_game.function,
                           .offset = pending_game.offset,
                           .native = pending_game.native,
                           .units = pending_game.units,
                           .location = location};
    if (sequence != pending_game.sequence)
        return;
    seen_name = named;
    seen_location = located;
    if (!history_game) {
        history_game = rv_alloc(self, sizeof *history_game);
        if (!history_game)
            return;
        memset(history_game, 0, sizeof *history_game);
    }
    struct game_row **group = &history_game->groups[index / GROUP_ROWS];
    if (!*group) {
        *group = rv_alloc(self, GROUP_ROWS * sizeof **group);
        if (!*group)
            return;
        memset(*group, 0, GROUP_ROWS * sizeof **group);
    }
    if (section) {
        unsigned i = 0;
        while (i < history_game->count && strcmp(name, history_game->names[i]))
            i++;
        if (i < SECTIONS) {
            if (i == history_game->count) {
                memcpy(history_game->names[i], name, LABEL_BYTES);
                history_game->count++;
            }
            row.section = i + 1;
        }
    }
    (*group)[index % GROUP_ROWS] = row;
}

static unsigned profile_json(char *out, unsigned capacity, unsigned index)
{
    if (!history_game || !history_game->groups[index / GROUP_ROWS])
        return 0;
    struct game_row row = history_game->groups[index / GROUP_ROWS][index % GROUP_ROWS];
    unsigned n = 0;
    if (row.section)
        n = rv_format(out, capacity, ",\"game_section\":\"%s\",\"game_units\":%u",
                      history_game->names[row.section - 1], (unsigned)row.units);
    if (row.location)
        n += rv_format(out + n, capacity - n,
                       ",\"vm_function\":%u,\"vm_offset\":%u,\"vm_native\":%d",
                       (unsigned)row.function, (unsigned)row.offset, (int)row.native);
    return n;
}
#else
#define profile_enable(enabled) ((void)0)
#define profile_reset() ((void)0)
#define profile_sample(index) ((void)0)
#define profile_json(out, capacity, index) ((void)(index), 0u)
#endif
