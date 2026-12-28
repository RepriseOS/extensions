/* SPDX-License-Identifier: GPL-3.0-only */

/* What a cart keeps between plays: its 256 saved values, its options, its
 * scores and the JSON files of store.*. The data folder is the cart's own, so
 * the names are fixed. save.bin, options.bin and scores.bin hold the bytes
 * PodBox writes to its .sav, .opt and .sco files. */

#include <string.h>

#include "shell.h"

#define SAVE_FILE "save.bin"
#define OPTIONS_FILE "options.bin"
#define SCORES_FILE "scores.bin"
/* The names of the cart's JSON files: the SDK lists no data folder. */
#define NAMES_FILE "names.bin"
#define NAME_BYTES 33

#define SAVE_VALUES 256
#define SAVE_BYTES (4 + SAVE_VALUES * 4 + 32)

/* Set until the disk took the write. */
static int save_owed, options_owed, scores_owed;
static uint32_t running_since, played_ms;
static int running;
static uint8_t record[ARCADE_SCORES_MAX];

/* The host moves file data by physical address. The program's own memory has
 * another address there, with cache lines of its own, so the data passes
 * through a block of the heap, which has one address. */
static int32_t read_file(const char *file, void *buffer, int32_t capacity)
{
    void *copy = eapp_alloc(capacity);
    if (!copy)
        return -1;
    int32_t bytes = eapp_data_read(file, copy, capacity);
    if (bytes > 0)
        memcpy(buffer, copy, bytes < capacity ? bytes : capacity);
    eapp_free(copy);
    return bytes;
}

static int write_file(const char *file, const void *buffer, int32_t bytes)
{
    void *copy = eapp_alloc(bytes ? bytes : 1);
    if (!copy)
        return -1;
    memcpy(copy, buffer, bytes);
    int failed = eapp_data_write(file, copy, bytes);
    eapp_free(copy);
    return failed;
}

static void load_save(void)
{
    static uint8_t bytes[SAVE_BYTES];
    static int32_t values[SAVE_VALUES];
    if (read_file(SAVE_FILE, bytes, sizeof bytes) != SAVE_BYTES ||
        memcmp(bytes, "PBGS", 4) != 0)
        return;
    memcpy(values, bytes + 4, sizeof values);
    arcade_restore(vm, values, bytes + 4 + sizeof values);
}

static void load_scores(void)
{
    static struct arcade_scores saved;
    int bytes = read_file(SCORES_FILE, record, sizeof record);
    if (bytes > 0 && bytes <= (int)sizeof record && arcade_scores_unpack(&saved, record, bytes))
        arcade_scores_restore(vm, &saved);
    arcade_scores(vm, NULL)->plays++;
}

static void load_names(void);

void store_load(void)
{
    uint8_t options[ARCADE_OPTIONS_MAX];
    save_owed = options_owed = scores_owed = running = 0;
    played_ms = 0;
    load_save();
    load_scores();
    int bytes = read_file(OPTIONS_FILE, options, sizeof options);
    if (bytes > 0 && bytes <= (int)sizeof options)
        arcade_options_unpack(vm, options, bytes);
    load_names();
}

static void write_save(void)
{
    static uint8_t bytes[SAVE_BYTES];
    const uint8_t *fractions;
    int changed;
    const int32_t *values = arcade_save(vm, &changed, &fractions);
    save_owed |= changed;
    if (!save_owed)
        return;
    memcpy(bytes, "PBGS", 4);
    memcpy(bytes + 4, values, SAVE_VALUES * 4);
    memcpy(bytes + 4 + SAVE_VALUES * 4, fractions, 32);
    save_owed = write_file(SAVE_FILE, bytes, sizeof bytes) != 0;
}

static void write_options(void)
{
    uint8_t bytes[ARCADE_OPTIONS_MAX];
    options_owed |= arcade_options_set(vm);
    if (!options_owed)
        return;
    int size = arcade_options_pack(vm, bytes, sizeof bytes);
    if (size > 0)
        options_owed = write_file(OPTIONS_FILE, bytes, size) != 0;
}

static void count_time(void)
{
    if (!running)
        return;
    uint32_t now = eapp_ticks_ms();
    played_ms += now - running_since;
    running_since = now;
}

void store_running(int on)
{
    count_time();
    running = on;
    running_since = eapp_ticks_ms();
}

static void write_scores(int leaving)
{
    int changed;
    struct arcade_scores *scores = arcade_scores(vm, &changed);
    scores_owed |= changed;
    if (!scores_owed && !leaving)
        return;
    count_time();
    scores->seconds += played_ms / 1000;
    played_ms %= 1000;
    int size = arcade_scores_pack(scores, record, sizeof record);
    if (size > 0)
        scores_owed = write_file(SCORES_FILE, record, size) != 0;
}

void store_write(int leaving)
{
    write_save();
    write_options();
    write_scores(leaving);
}

void store_options_changed(void)
{
    options_owed = 1;
    write_options();
}

void store_scores_changed(void)
{
    scores_owed = 1;
    write_scores(0);
}

/* The cart's JSON files, sorted; the disk keeps no two names that differ only
 * in case. */
static char names[ARCADE_STORE_FILES][NAME_BYTES];
static int name_count;

static void load_names(void)
{
    int bytes = read_file(NAMES_FILE, names, sizeof names);
    name_count = bytes > 0 && bytes <= (int)sizeof names ? bytes / NAME_BYTES : 0;
    for (int i = 0; i < name_count; i++)
        names[i][NAME_BYTES - 1] = 0;
}

static int same_name(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a;
        char y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y)
            return 0;
        if (!x)
            return 1;
    }
}

static int find_name(const char *name)
{
    for (int i = 0; i < name_count; i++)
        if (same_name(names[i], name))
            return i;
    return -1;
}

static int write_names(void)
{
    return write_file(NAMES_FILE, names, name_count * NAME_BYTES);
}

static const char *json_file(const char *name)
{
    static char file[NAME_BYTES + 5];
    eapp_format(file, sizeof file, "%s.json", name);
    return file;
}

static int32_t file_bytes(const char *name)
{
    uint8_t none;
    return eapp_data_read(json_file(name), &none, 0);
}

static int32_t on_read(void *ctx, const char *name, void *buffer, int32_t capacity)
{
    (void)ctx;
    if (capacity <= 0)
        return file_bytes(name);
    int32_t bytes = read_file(json_file(name), buffer, capacity);
    return bytes > capacity ? capacity : bytes;
}

static int on_write(void *ctx, const char *name, const void *buffer, int32_t bytes)
{
    (void)ctx;
    int at = find_name(name);
    int32_t total = bytes;
    for (int i = 0; i < name_count; i++) {
        int32_t held = i == at ? 0 : file_bytes(names[i]);
        total += held > 0 ? held : 0;
    }
    if (total > ARCADE_STORE_BYTES || (at < 0 && name_count == ARCADE_STORE_FILES) ||
        write_file(json_file(name), buffer, bytes) != 0)
        return 0;
    if (at >= 0)
        return 1;
    for (at = name_count; at && strcmp(names[at - 1], name) > 0; at--)
        memcpy(names[at], names[at - 1], NAME_BYTES);
    memset(names[at], 0, NAME_BYTES);
    memcpy(names[at], name, strlen(name));
    name_count++;
    return write_names() == 0;
}

static int on_remove(void *ctx, const char *name)
{
    (void)ctx;
    int at = find_name(name);
    if (at < 0)
        return 0;
    int gone = eapp_data_delete(json_file(name)) == 0;
    if (!gone && file_bytes(name) >= 0)
        return 0;
    name_count--;
    memmove(names[at], names[at + 1], (name_count - at) * NAME_BYTES);
    write_names();
    return gone;
}

static int on_list(void *ctx, char (*out)[NAME_BYTES], int most)
{
    (void)ctx;
    int count = name_count < most ? name_count : most;
    memcpy(out, names, count * NAME_BYTES);
    return count;
}

const struct arcade_store cart_store = {on_read, on_write, on_remove, on_list};
