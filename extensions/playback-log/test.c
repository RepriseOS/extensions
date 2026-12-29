/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "native.h"
#include "rv_api.h"
#include "columns.c"
#include "playback_log_config.c"

/* The strings of Apple hold UTF-8. */
#define osos_native_string_init(s) ((s)->data = NULL)
#define osos_native_string_assign_utf16(s, t, n) ((s)->data = (n) ? (char *)(t) : NULL)
#define osos_native_string_data(s) ((s)->data)
#define osos_native_string_destroy(s) ((void)(s))

static void mock_date(uint32_t seconds, struct DateTime *out)
{
    time_t when = seconds;
    struct tm *fields = gmtime(&when);
    uint8_t *date = (uint8_t *)out;
    date[DateTime_second] = (uint8_t)fields->tm_sec;
    date[DateTime_minute] = (uint8_t)fields->tm_min;
    date[DateTime_hour] = (uint8_t)fields->tm_hour;
    date[DateTime_day] = (uint8_t)fields->tm_mday;
    date[DateTime_month] = (uint8_t)(fields->tm_mon + 1);
    date[DateTime_year] = (uint8_t)(fields->tm_year + 1900);
    date[DateTime_year + 1] = (uint8_t)((fields->tm_year + 1900) >> 8);
}

#define DateTime_FromUnixSeconds mock_date

enum { FILE_COUNT = 8 };

static char output_text[FILE_COUNT][65536];
static char filenames[FILE_COUNT][260];
static uint32_t handles[FILE_COUNT], sizes[FILE_COUNT];
static int read_failure, read_error;

/* The files at the disk root are kept without the "/". */
static int file_index(const char *path)
{
    for (int i = 0; i < FILE_COUNT; i++)
        if (filenames[i][0] && !strcmp(filenames[i], path))
            return i;
    return -1;
}

static int handle_index(void *h)
{
    int i = (int)((uint32_t *)h - handles);
    assert(i >= 0 && i < FILE_COUNT);
    return i;
}

/* Apple's file calls of the import. */
static int mock_open(const struct osos_path *p, uint32_t mode, void **h)
{
    assert(mode == 1);
    int which = file_index(p->text);
    if (read_failure)
        return 1;
    if (which < 0)
        return (int)FileError_NotFound;
    *h = &handles[which];
    return 0;
}

static int mock_read(void *h, void *p, uint32_t n, uint32_t *r)
{
    int which = handle_index(h);
    *r = n < sizes[which] ? n : sizes[which];
    memcpy(p, output_text[which], *r);
    if (read_error)
        return read_error;
    return *r ? 0 : (int)FileError_EndOfFile;
}

#define osos_file_open mock_open
#define osos_file_read mock_read
#define osos_file_close(h) ((void)(h))

/* Event order of the import: settings writes, flushes and deletes. */
static char events[64];
static unsigned event_count;

static void note(char c)
{
    assert(event_count + 1 < sizeof events);
    events[event_count++] = c;
    events[event_count] = 0;
}

static int mock_delete(const struct osos_path *p)
{
    int which = file_index(p->text);
    if (which < 0)
        return -43;
    filenames[which][0] = 0;
    note('D');
    return 0;
}

#define osos_file_delete mock_delete
#define rv_module_entry import_entry
#include "import.c"
#undef rv_module_entry
#include "main.c"

static int module_fails, import_loads;
static const struct rv_descriptor *import_loaded;

int rv_module_load(rv_extension_handle ext, uint32_t module)
{
    assert(module == MODULE_IMPORT && !import_loaded);
    if (module_fails)
        return RV_NO_MEMORY;
    import_loads++;
    import_loaded = import_entry(ext);
    return RV_OK;
}

void rv_module_unload(rv_extension_handle ext, uint32_t module)
{
    (void)ext;
    assert(module == MODULE_IMPORT && import_loaded);
    import_loaded = NULL;
}

const void *rv_module_service(rv_extension_handle ext, uint32_t module)
{
    (void)ext;
    assert(module == MODULE_IMPORT);
    return import_loaded->service;
}

/* The core's file calls. One file is open at a time. */
static struct rv_file {
    int which;
    enum rv_file_mode mode;
    uint32_t at;
} opened;

static unsigned opens, open_now;
static int open_result, write_room = -1; /* the bytes that still fit, -1 for any */
static int on_file_task;

static struct rv_file *checked(struct rv_file *file)
{
    assert(on_file_task && open_now && file == &opened);
    return file;
}

int rv_file_open(rv_extension_handle ext, const char *name, enum rv_file_mode mode,
                 struct rv_file **file)
{
    (void)ext;
    assert(on_file_task && !open_now && name[0] == '/' && mode == RV_FILE_WRITE);
    *file = NULL;
    if (open_result)
        return open_result;
    int which = file_index(name + 1);
    if (which < 0) {
        for (which = 0; which < FILE_COUNT && filenames[which][0]; which++) {
        }
        assert(which < FILE_COUNT);
        strcpy(filenames[which], name + 1);
        memset(output_text[which], 0, sizeof output_text[which]);
        sizes[which] = 0;
    }
    opened = (struct rv_file){which, mode, 0};
    opens++;
    open_now = 1;
    *file = &opened;
    return RV_OK;
}

int rv_file_size(rv_extension_handle ext, struct rv_file *file, uint32_t *bytes)
{
    (void)ext;
    *bytes = sizes[checked(file)->which];
    return RV_OK;
}

int rv_file_seek(rv_extension_handle ext, struct rv_file *file, uint32_t offset)
{
    (void)ext;
    if (offset > sizes[checked(file)->which])
        return RV_BAD_ARGUMENT;
    file->at = offset;
    return RV_OK;
}

int rv_file_read(rv_extension_handle ext, struct rv_file *file, void *out,
                 uint32_t bytes, uint32_t *got)
{
    (void)ext;
    uint32_t left = sizes[checked(file)->which] - file->at;
    *got = bytes < left ? bytes : left;
    memcpy(out, output_text[file->which] + file->at, *got);
    file->at += *got;
    return RV_OK;
}

int rv_file_write(rv_extension_handle ext, struct rv_file *file, const void *data,
                  uint32_t bytes)
{
    (void)ext;
    int which = checked(file)->which;
    uint32_t n =
        write_room >= 0 && bytes > (uint32_t)write_room ? (uint32_t)write_room : bytes;
    assert(file->at == sizes[which] && sizes[which] + n < sizeof output_text[which]);
    memcpy(output_text[which] + sizes[which], data, n);
    file->at = sizes[which] += n;
    if (write_room >= 0)
        write_room -= (int)n;
    return n == bytes ? RV_OK : RV_DISK_ERROR;
}

void rv_file_close(rv_extension_handle ext, struct rv_file *file)
{
    (void)ext;
    if (file) {
        checked(file);
        open_now = 0;
    }
}

/* The core's file task. A call that waits is not queued twice. */
static enum rv_file_when job;
static int (*job_work)(void *);
static void (*job_done)(void *, int);

int rv_file_async(rv_extension_handle ext, enum rv_file_when when, int (*work_)(void *),
                  void (*done)(void *, int), void *arg)
{
    (void)ext;
    assert(!arg && work_ && done);
    job_work = work_;
    job_done = done;
    if (job != RV_FILE_WHEN_NOW)
        job = when;
    return RV_OK;
}

static void job_run(void)
{
    assert(job);
    job = RV_FILE_WHEN_NONE;
    on_file_task = 1;
    int result = job_work(NULL);
    on_file_task = 0;
    assert(!open_now);
    job_done(NULL, result);
}

static int masked;

uint32_t rv_irq_save(void)
{
    assert(!masked++);
    return 0;
}

void rv_irq_restore(uint32_t state)
{
    (void)state;
    assert(masked-- == 1);
}

static unsigned blocks, allocations_left = UINT32_MAX;

void *rv_alloc(rv_extension_handle ext, uint32_t bytes)
{
    (void)ext;
    assert(!masked && !on_file_task);
    if (!allocations_left)
        return NULL;
    allocations_left--;
    blocks++;
    return calloc(1, bytes);
}

void rv_free(rv_extension_handle ext, void *block)
{
    (void)ext;
    assert(!masked && !on_file_task);
    blocks -= block != NULL;
    free(block);
}

static unsigned errors, warnings;

uint32_t rv_log_write(rv_extension_handle ext, uint32_t level, const char *format, ...)
{
    (void)ext;
    (void)format;
    errors += level == RV_LOG_LEVEL_ERROR;
    warnings += level == RV_LOG_LEVEL_WARN;
    return 0;
}

/* The events library: the tracks that ended and are not read. */
enum { ENDED_MAX = 4 };

static struct ended {
    struct rv_track_ended record;
    const char *text[RV_TRACK_TEXT_COUNT];
} ended[ENDED_MAX];

static unsigned ended_first, ended_count;
static int listens;

int rv_event_listen(rv_extension_handle ext, uint32_t wanted, int on)
{
    (void)ext;
    assert(wanted ==
           (RV_EVENT_BIT(RV_EVENT_TRACK_ENDED) | RV_EVENT_BIT(RV_EVENT_SONG)));
    listens = on;
    return RV_OK;
}

int rv_event_track_ended(rv_extension_handle ext, struct rv_track_ended *out,
                         char *text, uint32_t capacity, uint32_t *lost)
{
    (void)ext;
    *lost = 0;
    assert(out->size == sizeof *out && capacity >= RV_TRACK_TEXTS_BYTES);
    if (!listens || ended_first == ended_count)
        return RV_NOT_FOUND;
    const struct ended *from = &ended[ended_first++];
    *out = from->record;
    out->size = sizeof *out;
    uint32_t at = 0;
    for (unsigned i = 0; i < RV_TRACK_TEXT_COUNT; i++) {
        /* The cut of the core's events_feed_track. */
        uint32_t n = (uint32_t)strlen(from->text[i]);
        if (n > RV_TRACK_TEXT_MAX - 1)
            for (n = RV_TRACK_TEXT_MAX - 1; (from->text[i][n] & 0xc0) == 0x80;)
                n--;
        out->text[i] = (uint16_t)at;
        memcpy(text + at, from->text[i], n);
        text[at + n] = 0;
        at += n + 1;
    }
    return RV_OK;
}

/* The player, its track and the record of the song that plays. */
static uint8_t player_data[MediaPlayer_mutex + 64], track_data[64], record_data[512];
static int locked;

void *MediaPlayer_Instance = player_data;

int Mutex_Lock(void *mutex)
{
    assert(mutex == player_data + MediaPlayer_mutex && !locked++);
    return 0;
}

int Mutex_Unlock(void *mutex)
{
    assert(mutex == player_data + MediaPlayer_mutex && locked-- == 1);
    return 0;
}

static const char *album_artist_tag; /* NULL without the Album Artists extension */

static uint32_t album_artist_text(const void *record, uint16_t *text, uint32_t units)
{
    assert(record == record_data && locked && strlen(album_artist_tag) < units);
    strcpy((char *)text, album_artist_tag);
    return (uint32_t)strlen(album_artist_tag);
}

const void *rv_extension_service(const char *id)
{
    static const struct album_artists_service albums = {.read = album_artist_text};
    assert(!strcmp(id, ALBUM_ARTISTS_ID));
    return album_artist_tag ? &albums : NULL;
}

static void song(uint32_t id)
{
    RV_FIELD(player_data, MediaPlayer_current_track, void *) = track_data;
    RV_FIELD(track_data, MediaTrack_record, void *) = record_data;
    RV_FIELD(record_data, MediaRecord_dbid, uint32_t) = id;
    if (listens)
        event(RV_EVENT_SONG, 0);
}

/* The name and the header of the report under the settings. */
static const char *report_name(void)
{
    static char name[PLAYBACK_LOG_NAME_MAX];
    char header[PLAYBACK_LOG_HEADER_MAX];
    uint32_t size =
        playback_log_header(&output.layout, output.csv ? ',' : '\t', header);
    playback_log_file_name(&output.layout, header, size, output.csv, name);
    return name;
}

/* The settings store: ints by key, the order blob, and the declared fallbacks. */
static int32_t stored[KEY_FILE_TYPE + 1];
static uint8_t has[KEY_FILE_TYPE + 1];
static uint8_t stored_order[PLAYBACK_LOG_COLUMN_COUNT];

static void store_clear(void)
{
    memset(stored, 0, sizeof stored);
    memset(has, 0, sizeof has);
    event_count = 0;
    events[0] = 0;
}

static void put(uint16_t key, int32_t value)
{
    stored[key] = value;
    has[key] = 1;
}

int32_t rv_setting_int_get(rv_extension_handle ext, uint16_t key)
{
    (void)ext;
    assert(key && key <= KEY_FILE_TYPE && key != KEY_ORDER);
    if (has[key])
        return stored[key];
    return key == KEY_COLUMNS ? -1 : 0;
}

uint32_t rv_setting_read(rv_extension_handle ext, uint16_t key, void *out,
                         uint32_t capacity)
{
    (void)ext;
    assert(key && key <= KEY_FILE_TYPE);
    if (!has[key])
        return 0;
    if (key == KEY_ORDER) {
        assert(capacity >= sizeof stored_order);
        memcpy(out, stored_order, sizeof stored_order);
        return sizeof stored_order;
    }
    assert(capacity >= sizeof(int32_t));
    memcpy(out, &stored[key], sizeof(int32_t));
    return sizeof(int32_t);
}

/* Like the core, a write calls setting_changed. */
int rv_setting_write(rv_extension_handle ext, uint16_t key, uint8_t type,
                     const void *data, uint32_t bytes)
{
    (void)ext;
    assert(key && key <= KEY_FILE_TYPE);
    if (key == KEY_ORDER) {
        assert(type == RV_SETTING_TYPE_BLOB && bytes == sizeof stored_order);
        memcpy(stored_order, data, bytes);
        has[key] = 1;
    } else {
        assert(type == (key == KEY_FORMAT || key == KEY_FILE_TYPE || key == KEY_COLUMNS
                            ? RV_SETTING_TYPE_INT
                            : RV_SETTING_TYPE_BOOL));
        assert(bytes == sizeof(int32_t));
        int32_t value;
        memcpy(&value, data, bytes);
        put(key, value);
    }
    note('0' + key);
    changed(key);
    return 0;
}

static int flush_result;

int rv_setting_flush(rv_extension_handle self)
{
    (void)self;
    note('F');
    return flush_result;
}

void rv_ui_refresh(rv_extension_handle ext, const char *screen)
{
    (void)ext;
    (void)screen;
}

void rv_ui_highlight(rv_extension_handle ext, const char *screen, uint32_t row)
{
    (void)ext;
    (void)screen;
    (void)row;
}

uint32_t rv_format(char *out, uint32_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int size = vsnprintf(out, capacity, format, args);
    va_end(args);
    return (uint32_t)size;
}

/* Settings as an old cfg asked for them, logging on, applied as a change. */
static void apply(const char *text)
{
    struct playback_log_config config;
    playback_log_config_parse(&config, text, (uint32_t)strlen(text));
    put(KEY_ENABLED, 1);
    put(KEY_FORMAT, config.format - 1);
    put(KEY_PODCASTS, config.podcasts);
    put(KEY_AUDIOBOOKS, config.audiobooks);
    uint32_t mask = 0;
    for (unsigned i = 0; i < config.column_count; i++)
        mask |= 1u << config.columns[i];
    put(KEY_COLUMNS, (int32_t)playback_log_setting_from_mask(mask));
    playback_log_order_from_list(stored_order, config.columns, config.column_count);
    has[KEY_ORDER] = 1;
    changed(RV_SETTING_KEY_ALL);
}

static void cfg_file(int slot, const char *path, const char *text)
{
    strcpy(filenames[slot], path);
    strcpy(output_text[slot], text);
    sizes[slot] = (uint32_t)strlen(text);
}

/* The first load of the extension on a store with nothing in it. */
static void first_load(void)
{
    settings_ready = 0;
    changed(RV_SETTING_KEY_ALL);
}

static uint32_t bit(unsigned column)
{
    return 1u << column;
}

static const uint8_t readme_columns[] = {
    PLAYBACK_LOG_COLUMN_START_UTC,   PLAYBACK_LOG_COLUMN_ARTIST,
    PLAYBACK_LOG_COLUMN_ALBUM,       PLAYBACK_LOG_COLUMN_TITLE,
    PLAYBACK_LOG_COLUMN_LISTENED_MS, PLAYBACK_LOG_COLUMN_LENGTH_MS,
    PLAYBACK_LOG_COLUMN_ENDED,
};
static const char readme_header[] =
    "start_utc\tartist\talbum\ttitle\tlistened_ms\tlength_ms\tended\n";

static void test_parser(void)
{
    struct playback_log_config config;
    playback_log_config_parse(&config, "", 0);
    assert(config.format == PLAYBACK_LOG_SCROBBLER && !config.podcasts &&
           !config.audiobooks && config.column_count == PLAYBACK_LOG_COLUMN_COUNT);
    const char *text =
        " # comment\r\n format = both\ninclude_podcasts=1\ninclude_audiobooks=1";
    playback_log_config_parse(&config, text, (uint32_t)strlen(text));
    assert(config.format == 3 && config.podcasts && config.audiobooks);
    text = "format=detailed\nformat=bad\ninclude_podcasts=2\nfoo=1\nformat=both=bad";
    playback_log_config_parse(&config, text, (uint32_t)strlen(text));
    assert(config.format == PLAYBACK_LOG_DETAILED && !config.podcasts);
    char huge[2048];
    memset(huge, 'x', sizeof(huge));
    playback_log_config_parse(&config, huge, sizeof(huge));
    assert(config.format == PLAYBACK_LOG_SCROBBLER);
    memcpy(huge, "format=both", 11);
    huge[200] = '\n';
    playback_log_config_parse(&config, huge, 201);
    assert(config.format == PLAYBACK_LOG_SCROBBLER);
    playback_log_config_parse(&config, "format=both\0x\n", 14);
    assert(config.format == PLAYBACK_LOG_SCROBBLER);
    memset(huge, ' ', sizeof(huge));
    memcpy(huge, "format=both", 11);
    huge[600] = '\n';
    playback_log_config_parse(&config, huge, 601);
    assert(config.format == PLAYBACK_LOG_SCROBBLER);

    text = "columns = title, artist, start_utc ";
    playback_log_config_parse(&config, text, (uint32_t)strlen(text));
    assert(config.column_count == 3 && config.columns[0] == PLAYBACK_LOG_COLUMN_TITLE &&
           config.columns[1] == PLAYBACK_LOG_COLUMN_ARTIST &&
           config.columns[2] == PLAYBACK_LOG_COLUMN_START_UTC);
    const char *invalid[] = {
        "columns=title,title", "columns=title,unknown", "columns=",
        "columns=title,",      "columns=,title",        "columns=title,,artist"};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        playback_log_config_parse(&config, invalid[i], (uint32_t)strlen(invalid[i]));
        assert(config.column_count == PLAYBACK_LOG_COLUMN_COUNT);
    }
    text = "columns=title\ncolumns=artist,unknown";
    playback_log_config_parse(&config, text, (uint32_t)strlen(text));
    assert(config.column_count == 1 && config.columns[0] == PLAYBACK_LOG_COLUMN_TITLE);
    char all[PLAYBACK_LOG_CONFIG_MAX] = "columns=";
    for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++) {
        if (i)
            strcat(all, ",");
        strcat(all, playback_log_column_names[i]);
    }
    assert(strlen(all) > 96);
    playback_log_config_parse(&config, all, (uint32_t)strlen(all));
    assert(config.column_count == PLAYBACK_LOG_COLUMN_COUNT);
    for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
        assert(config.columns[i] == i);
}

static void test_columns(void)
{
    uint8_t order[PLAYBACK_LOG_COLUMN_COUNT];
    struct playback_log_layout layout;
    char header[PLAYBACK_LOG_HEADER_MAX + 1], name[PLAYBACK_LOG_NAME_MAX];
    uint32_t size;

    /* Every column in table order writes playback-v3.tsv, as with none chosen. */
    playback_log_order_default(order);
    playback_log_layout_build(&layout, 0, order);
    size = playback_log_header(&layout, '\t', header);
    playback_log_file_name(&layout, header, size, 0, name);
    assert(layout.count == PLAYBACK_LOG_COLUMN_COUNT &&
           !strcmp(name, "playback-v3.tsv"));
    assert(size < PLAYBACK_LOG_HEADER_MAX);
    size = playback_log_header(&layout, ',', header);
    header[size] = 0;
    playback_log_file_name(&layout, header, size, 1, name);
    assert(!strcmp(name, "playback-v3.csv") &&
           !strncmp(header, "version,session,end_utc,", 24));

    /* The old README's list, by moves or straight from the list, keeps its file name. */
    uint32_t mask = 0;
    for (unsigned i = 0; i < sizeof readme_columns; i++)
        mask |= bit(readme_columns[i]);
    for (unsigned row = 0; row < sizeof readme_columns; row++) {
        playback_log_layout_build(&layout, mask, order);
        unsigned from = row;
        while (layout.columns[from] != readme_columns[row])
            from++;
        playback_log_order_move(order, mask, from, row);
    }
    assert(playback_log_order_valid(order, sizeof order));
    playback_log_layout_build(&layout, mask, order);
    size = playback_log_header(&layout, '\t', header);
    header[size] = 0;
    playback_log_file_name(&layout, header, size, 0, name);
    assert(!strcmp(header, readme_header));
    assert(!strcmp(name, "playback-v3-86549DAA.tsv"));
    /* The CSV header hashes to its own suffix. */
    size = playback_log_header(&layout, ',', header);
    header[size] = 0;
    playback_log_file_name(&layout, header, size, 1, name);
    assert(!strcmp(header, "start_utc,artist,album,title,listened_ms,length_ms,ended\n"));
    assert(!strcmp(name, "playback-v3-75BDE5D8.csv"));
    playback_log_order_from_list(order, readme_columns, sizeof readme_columns);
    assert(playback_log_order_valid(order, sizeof order));
    playback_log_layout_build(&layout, mask, order);
    assert(!memcmp(layout.columns, readme_columns, sizeof readme_columns));
    for (unsigned i = sizeof readme_columns, next = 0; i < PLAYBACK_LOG_COLUMN_COUNT;
         i++) {
        while (mask & bit(next))
            next++;
        assert(order[i] == next++);
    }

    /* A move shifts only the chosen columns; an unchosen one keeps its slot. */
    playback_log_order_default(order);
    mask = bit(0) | bit(2) | bit(4);
    playback_log_order_move(order, mask, 2, 0);
    assert(order[0] == 4 && order[1] == 1 && order[2] == 0 && order[3] == 3 &&
           order[4] == 2);
    playback_log_layout_build(&layout, mask | bit(1), order);
    assert(layout.count == 4 && layout.columns[0] == 4 && layout.columns[1] == 1 &&
           layout.columns[2] == 0 && layout.columns[3] == 2);
    playback_log_order_move(order, mask, 0, 2);
    playback_log_order_move(order, mask, 9, 0);
    for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
        assert(order[i] == i);

    assert(!playback_log_order_valid(order, sizeof order - 1));
    order[3] = order[4];
    assert(!playback_log_order_valid(order, sizeof order));
    order[3] = PLAYBACK_LOG_COLUMN_COUNT;
    assert(!playback_log_order_valid(order, sizeof order));

    /* The Columns screen's bits map to columns one to one, both ways. */
    uint32_t seen = 0;
    for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
        seen |= bit(playback_log_column_at[i]);
    assert(seen == ~0u);
    assert(playback_log_mask_from_setting(1) == bit(PLAYBACK_LOG_COLUMN_TITLE));
    for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++) {
        assert(playback_log_mask_from_setting(bit(i)) ==
               bit(playback_log_column_at[i]));
        assert(playback_log_setting_from_mask(bit(playback_log_column_at[i])) ==
               bit(i));
    }
    assert(playback_log_setting_from_mask(~0u) == ~0u);

    assert(playback_log_includes(0, 0, 0) &&
           playback_log_includes(MediaKind_Music, 0, 0));
    assert(!playback_log_includes(MediaKind_Podcast, 0, 1) &&
           playback_log_includes(MediaKind_Podcast, 1, 0));
    assert(!playback_log_includes(MediaKind_Audiobook, 1, 0) &&
           playback_log_includes(MediaKind_Audiobook, 0, 1));
    assert(!playback_log_includes(MediaKind_Movie, 1, 1) &&
           !playback_log_includes(MediaKind_MusicVideo, 1, 1));
}

static void test_import(void)
{
    /* The old README's cfg: every option stored, Format last, then flushed and deleted. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg",
             "format=both\ninclude_podcasts=1\ninclude_audiobooks=0\n"
             "columns=start_utc,artist,album,title,listened_ms,length_ms,ended\n");
    first_load();
    assert(!strcmp(events, "56342FD") && file_index("/Reprise/playback-log.cfg") < 0);
    assert(stored[KEY_FORMAT] == FORMAT_BOTH && stored[KEY_PODCASTS] == 1 &&
           stored[KEY_AUDIOBOOKS] == 0 && stored[KEY_ENABLED] == 0);
    uint32_t mask = 0;
    for (unsigned i = 0; i < sizeof readme_columns; i++)
        mask |= bit(readme_columns[i]);
    assert((uint32_t)stored[KEY_COLUMNS] == playback_log_setting_from_mask(mask));
    assert(!memcmp(stored_order, readme_columns, sizeof readme_columns));
    assert(!strcmp(report_name(), "playback-v3-86549DAA.tsv"));
    assert(output.outputs == 3 && output.podcasts && !output.audiobooks);

    /* With both files, /Reprise wins and both go. */
    store_clear();
    cfg_file(2, config_paths[1], "format=detailed");
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    first_load();
    assert(!strcmp(events, "562FDD") && stored[KEY_FORMAT] == FORMAT_BOTH);
    assert(file_index(config_paths[0]) < 0 && file_index(config_paths[1]) < 0);
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg",
             "format=both\ninclude_podcasts=1\ninclude_audiobooks=0\n"
             "columns=start_utc,artist,album,title,listened_ms,length_ms,ended\n");
    first_load();

    /* A later load finds Format stored and imports nothing. */
    cfg_file(3, "/Reprise/playback-log.cfg", "format=detailed");
    event_count = 0;
    events[0] = 0;
    first_load();
    assert(!event_count && stored[KEY_FORMAT] == FORMAT_BOTH);

    /* The old path, when /Reprise has none; every column keeps the defaults. */
    store_clear();
    filenames[3][0] = 0;
    cfg_file(2, config_paths[1], "format=detailed");
    first_load();
    assert(!strcmp(events, "562FD") && file_index(config_paths[1]) < 0);
    assert(stored[KEY_FORMAT] == FORMAT_DETAILED && !has[KEY_COLUMNS] &&
           !has[KEY_ORDER]);
    assert(!strcmp(report_name(), "playback-v3.tsv"));

    /* Every column in a new order stores the order only. */
    store_clear();
    char all[PLAYBACK_LOG_CONFIG_MAX] = "columns=session,version";
    for (unsigned i = PLAYBACK_LOG_COLUMN_END_UTC; i < PLAYBACK_LOG_COLUMN_COUNT; i++) {
        strcat(all, ",");
        strcat(all, playback_log_column_names[i]);
    }
    cfg_file(3, "/Reprise/playback-log.cfg", all);
    first_load();
    assert(!strcmp(events, "5642FD") && !has[KEY_COLUMNS] && has[KEY_ORDER]);
    assert(stored_order[0] == PLAYBACK_LOG_COLUMN_SESSION &&
           stored_order[1] == PLAYBACK_LOG_COLUMN_VERSION &&
           stored_order[2] == PLAYBACK_LOG_COLUMN_END_UTC);
    assert(output.layout.count == PLAYBACK_LOG_COLUMN_COUNT &&
           strcmp(report_name(), "playback-v3.tsv"));

    /* No cfg: only the marker. */
    store_clear();
    first_load();
    assert(!strcmp(events, "2F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);

    /* A cfg that fails to read stays, and the next load tries again. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    read_error = -1;
    first_load();
    read_error = 0;
    assert(!strcmp(events, "") && !has[KEY_FORMAT]);
    assert(file_index("/Reprise/playback-log.cfg") == 3);
    first_load();
    assert(!strcmp(events, "562FD") && stored[KEY_FORMAT] == FORMAT_BOTH);
    assert(file_index("/Reprise/playback-log.cfg") < 0);

    /* A cfg stays when its settings did not reach the disk. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    flush_result = RV_DISK_ERROR;
    first_load();
    flush_result = RV_OK;
    assert(!strcmp(events, "562F") && stored[KEY_FORMAT] == FORMAT_BOTH);
    assert(file_index("/Reprise/playback-log.cfg") == 3);

    /* An empty cfg imports the defaults and goes. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "");
    first_load();
    assert(!strcmp(events, "562FD") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") < 0);

    /* A cfg over 1 KiB gives the defaults and stays, as before. */
    store_clear();
    char big[PLAYBACK_LOG_CONFIG_MAX + 2];
    memset(big, '#', sizeof big - 1);
    big[sizeof big - 1] = 0;
    memcpy(big, "format=both\n", 12);
    cfg_file(3, "/Reprise/playback-log.cfg", big);
    first_load();
    assert(!strcmp(events, "2F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") == 3);

    /* A cfg that fails to open stays, and the next load tries again; the old path's
     * file is not read in its place. */
    store_clear();
    cfg_file(2, config_paths[1], "format=detailed");
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    read_failure = 1;
    first_load();
    read_failure = 0;
    assert(!strcmp(events, "") && !has[KEY_FORMAT]);
    assert(file_index(config_paths[0]) == 3 && file_index(config_paths[1]) == 2);
    filenames[2][0] = 0;

    /* After Reset All Settings, a cfg left on disk is not imported. */
    store_clear();
    settings_ready = 1;
    changed(RV_SETTING_KEY_ALL);
    assert(!strcmp(events, "2F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") == 3);

    /* The events and the reports come with the first switch to on. */
    store_clear();
    filenames[3][0] = 0;
    assert(!blocks && !listens);
    put(KEY_ENABLED, 1);
    first_load();
    assert(enabled && listens && blocks == 1);
    store_clear();
    settings_ready = 1;
    changed(RV_SETTING_KEY_ALL);
    assert(!stored[KEY_ENABLED] && !enabled && !listens && !blocks);

    /* A boot that finds Format stored leaves the module for the import alone. */
    int imports = import_loads;
    first_load();
    assert(!enabled && import_loads == imports);

    /* A boot without memory for the import leaves the cfg. The next change of a
     * setting imports it and keeps what the user stored. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both\ninclude_podcasts=1");
    module_fails = 1;
    first_load();
    assert(!strcmp(events, "") && !has[KEY_FORMAT] && import_due);
    put(KEY_FORMAT, FORMAT_DETAILED);
    changed(KEY_FORMAT); /* still no memory */
    assert(import_due && file_index("/Reprise/playback-log.cfg") == 3);
    module_fails = 0;
    put(KEY_AUDIOBOOKS, 1);
    changed(KEY_AUDIOBOOKS);
    assert(!import_due && file_index("/Reprise/playback-log.cfg") < 0);
    assert(!strcmp(events, "5FD") && stored[KEY_FORMAT] == FORMAT_DETAILED &&
           stored[KEY_PODCASTS] == 1 && stored[KEY_AUDIOBOOKS] == 1);
    assert(output.outputs == 2 && output.podcasts && output.audiobooks);
    imports = import_loads;
    changed(KEY_AUDIOBOOKS);
    assert(import_loads == imports);

    /* A reset stores the default Format and drops the import, as after a boot that
     * had memory. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    module_fails = 1;
    first_load();
    module_fails = 0;
    store_clear();
    changed(RV_SETTING_KEY_ALL);
    assert(!import_due && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    changed(KEY_PODCASTS);
    assert(import_loads == imports);
    filenames[3][0] = 0;
    store_clear();
}

static void test_numbers(void)
{
    assert(!qualified(30000, 30000) && qualified(30001, 15001));
    assert(!qualified(180000, 89999) && qualified(180000, 90000));
    assert(!qualified(3600000, 239999) && qualified(3600000, 240000));

    assert(percent_listened(1000, 0) == 0 && percent_listened(0, 0) == 0);
    assert(percent_listened(0, 180000) == 0);
    assert(percent_listened(30000, 180000) == 16);
    assert(percent_listened(180000, 180000) == 100);
    assert(percent_listened(74000, 112120) == 66);
    assert(percent_listened(112120, 112120) == 100);
    assert(percent_listened(103600, 103600) == 100);
    assert(percent_listened(400000, 180000) == 222);
    assert(percent_listened(50000000u, 60000000u) == 83);
    assert(percent_listened(UINT32_MAX - 1, UINT32_MAX) == 99);
    assert(percent_listened(UINT32_MAX, UINT32_MAX) == 100);
    const uint32_t samples[] = {
        0, 1, 2, 99, 100, 101, 1000, 112120, 42949672u, 42949673u,
        50000000u, 0x7fffffffu, UINT32_MAX - 1, UINT32_MAX,
    };
    for (unsigned i = 0; i < sizeof samples / sizeof samples[0]; i++) {
        for (unsigned j = 1; j < sizeof samples / sizeof samples[0]; j++) {
            uint32_t a = samples[i], b = samples[j];
            assert(percent_listened(a, b) == (uint32_t)((uint64_t)a * 100 / b));
        }
    }
}

/* The rows are those of version 0.5.0 for the same tracks. */
static struct ended played(void)
{
    return (struct ended){
        .record = {.persistent_id = {0x89abcdef, 0x01234567},
                   .media_kind = MediaKind_Music,
                   .start_local = 1700007200,
                   .start_utc = 1700000000,
                   .end_local = 1700007250,
                   .end_utc = 1700000050,
                   .listened_ms = 30000,
                   .length_ms = 180000,
                   .position_ms = 170000,
                   .plays_before = 2,
                   .plays = 2,
                   .skips_before = 0,
                   .skips = 1,
                   .sample_rate = 44100,
                   .queue_position = 3,
                   .queue_length = 12,
                   .track = 1,
                   .disc = 1,
                   .year = 2026,
                   .bitrate = 256,
                   .ending = RV_TRACK_ENDING_SKIP,
                   .rating = 80},
        .text = {"A\tB\nC", "A\tB\nC", "A\tB\nC", "A\tB\nC", "A\tB\nC"},
    };
}

static void add(struct ended track)
{
    if (ended_first == ended_count)
        ended_first = ended_count = 0;
    assert(ended_count < ENDED_MAX);
    ended[ended_count++] = track;
}

static void end(struct ended track)
{
    add(track);
    event(RV_EVENT_TRACK_ENDED, 0);
}

static const char *text_of(const char *name)
{
    int which = file_index(name);
    return which < 0 ? NULL : output_text[which];
}

static void forget(void)
{
    memset(filenames, 0, sizeof filenames);
    ended_first = ended_count = 0;
    opens = errors = warnings = 0;
}

#define SCROBBLER_HEADER "#AUDIOSCROBBLER/1.1\n#TZ/UTC\n#CLIENT/RepriseOS\n"
#define SCROBBLER_ROW "A B C\tA B C\tA B C\t1\t180\tS\t1700000000\t\n"

static void test_rows(void)
{
    char header[PLAYBACK_LOG_HEADER_MAX + 1], expected[4096];

    /* Nothing is written before the disk runs, and the file is new then. */
    forget();
    apply("format=both");
    assert(listens && blocks == 2);
    end(played());
    assert(job == RV_FILE_WHEN_DISK_RUNS && !opens && blocks == 4);
    job_run();
    assert(blocks == 2 && !waiting_bytes && !strcmp(session, "20231115-001410"));
    assert(!strcmp(text_of(".scrobbler.log"), SCROBBLER_HEADER SCROBBLER_ROW));
    header[playback_log_header(&output.layout, '\t', header)] = 0;
    snprintf(expected, sizeof expected,
             "%s3\t20231115-001410\t1700000050\t+02:00\t2023-11-15 00:13:20\t"
             "2023-11-15 00:14:10\t30000\t180000\t16\tskip\tskipped\tA B C\t\tA B C\t"
             "A B C\t1\t1\t2026\tA B C\tA B C\t256\t44100\t4\t2\t1\toff\toff\t3\t12\t"
             "0123456789ABCDEF\t1700000000\t170000\n",
             header);
    assert(!strcmp(text_of("playback-v3.tsv"), expected));

    /* A second save appends. The session stays that of the first row. */
    struct ended track = played();
    track.record.listened_ms = 90000;
    track.record.counted = 1;
    track.record.plays = 3;
    track.record.skips = 0;
    track.record.ending = RV_TRACK_ENDING_END;
    track.record.end_utc = 1700000400;
    track.record.end_local = 1700000400 - 12600;
    track.record.shuffle = 1;
    track.record.repeat = 2;
    end(track);
    job_run();
    assert(!strcmp(text_of(".scrobbler.log"), SCROBBLER_HEADER SCROBBLER_ROW
                   "A B C\tA B C\tA B C\t1\t180\tL\t1700000000\t\n"));
    const char *report = text_of("playback-v3.tsv") + strlen(expected);
    assert(!strncmp(report, "3\t20231115-001410\t1700000400\t-03:30\t", 36));
    assert(strstr(report, "\t90000\t180000\t50\tend\tplayed\t"));
    assert(strstr(report, "\t4\t3\t0\ton\tall\t"));

    /* A track without time listened, and one of a kind that is off, has no row. */
    track.record.listened_ms = 0;
    end(track);
    track = played();
    track.record.media_kind = MediaKind_Podcast;
    end(track);
    assert(!job && blocks == 2);

    /* Two saves before the first `done`. */
    apply("format=scrobbler");
    end(played());
    on_file_task = 1;
    save(NULL);
    on_file_task = 0;
    end(played());
    job_run();
    assert(blocks == 1 && !waiting_bytes);
    report = text_of(".scrobbler.log");
    unsigned lines = 0;
    for (const char *c = report; *c; c++)
        lines += *c == '\n';
    assert(lines == 3 + 4);

    /* Much text does not wait for the disk. */
    while (job != RV_FILE_WHEN_NOW)
        end(played());
    assert(waiting_bytes > WAITING_MOST && waiting_bytes < WAITING_MOST + 256);
    opens = 0;
    job_run();
    assert(opens == 1 && blocks == 1);
}

static void test_settings(void)
{
    /* The README's column list appends to the report started for it. */
    forget();
    cfg_file(4, "playback-v3-86549DAA.tsv", readme_header);
    apply("format=detailed\ncolumns=start_utc,artist,album,title,listened_ms,length_ms,"
          "ended");
    end(played());
    /* The layout changes with a row waiting. Each row goes to its own file. */
    apply("format=detailed\ncolumns=title,artist");
    assert(blocks == 3);
    end(played());
    /* A track that ended before a change has the row of the old settings. */
    add(played());
    apply("format=detailed\ncolumns=title");
    end(played());
    job_run();
    assert(blocks == 1 && opens == 3);
    char expected[256];
    snprintf(expected, sizeof expected, "%s%s", readme_header,
             "1700000000\tA B C\tA B C\tA B C\t30000\t180000\tskip\n");
    assert(!strcmp(text_of("playback-v3-86549DAA.tsv"), expected));
    assert(!strcmp(text_of(report_name()), "title\nA B C\n"));
    unsigned files = 0;
    for (unsigned i = 0; i < FILE_COUNT; i++)
        if (filenames[i][0]) {
            files++;
            if (!strncmp(output_text[i], "title\tartist\n", 13))
                assert(!strcmp(output_text[i],
                               "title\tartist\nA B C\tA B C\nA B C\tA B C\n"));
        }
    assert(files == 3);

    /* Turning the log off keeps the rows that wait. */
    end(played());
    put(KEY_ENABLED, 0);
    changed(KEY_ENABLED);
    assert(!enabled && !listens && blocks == 2);
    job_run();
    assert(!blocks);
    apply("format=detailed\ncolumns=title");
    assert(!strcmp(text_of(report_name()), "title\nA B C\nA B C\n"));
}

static void test_failures(void)
{
    /* A file with another header stays as it is until the settings change. */
    forget();
    apply("format=detailed\ncolumns=title");
    end(played());
    job_run();
    char *text = output_text[file_index(report_name())];
    text[0] = 'X';
    end(played());
    end(played());
    job_run();
    assert(!strcmp(text, "Xitle\nA B C\n") && errors == 1 && blocks == 1);
    text[0] = 't';
    end(played());
    assert(!job && blocks == 1);
    changed(KEY_COLUMNS);
    end(played());
    job_run();
    assert(!strcmp(text, "title\nA B C\nA B C\n"));
    /* So does a file shorter than its header. */
    sizes[file_index(report_name())] = 3;
    end(played());
    job_run();
    assert(sizes[file_index(report_name())] == 3 && errors == 2);

    /* .scrobbler.log keeps the header of another program. */
    forget();
    apply("format=scrobbler");
    cfg_file(0, ".scrobbler.log", "#AUDIOSCROBBLER/1.1\n");
    end(played());
    job_run();
    assert(!strcmp(text_of(".scrobbler.log"), "#AUDIOSCROBBLER/1.1\n" SCROBBLER_ROW));

    /* A full disk: what fits stays, and no row follows the partial one. */
    write_room = 10;
    end(played());
    end(played());
    job_run();
    assert(sizes[0] == strlen("#AUDIOSCROBBLER/1.1\n" SCROBBLER_ROW) + 10);
    write_room = -1;
    end(played());
    assert(!job && errors == 1 && blocks == 1);
    configure();

    /* A partial header. */
    forget();
    write_room = 10;
    end(played());
    job_run();
    write_room = -1;
    assert(sizes[0] == 10 && errors == 1);
    configure();

    /* A file that does not open loses its rows and takes the next. */
    forget();
    open_result = RV_CONFLICT;
    end(played());
    job_run();
    open_result = 0;
    assert(warnings == 1 && !errors && file_index(".scrobbler.log") < 0);
    end(played());
    job_run();
    assert(!strcmp(text_of(".scrobbler.log"), SCROBBLER_HEADER SCROBBLER_ROW));

    /* Without memory the track stays in the core. Without memory for the row it is
     * lost. Without memory for a report that report is off. */
    forget();
    allocations_left = 0;
    end(played());
    assert(ended_first == 0 && !job);
    allocations_left = 1;
    event(RV_EVENT_TRACK_ENDED, 0);
    assert(ended_first == 1 && !job && blocks == 1);
    allocations_left = 1;
    apply("format=both");
    assert(errors == 1 && reports[SCROBBLER] && !reports[DETAILED]);
    allocations_left = UINT32_MAX;
    end(played());
    job_run();
    assert(text_of(".scrobbler.log") && file_index("playback-v3.tsv") < 0);
    configure();
    assert(reports[DETAILED] && blocks == 2);
}

static void test_album_artist(void)
{
    forget();
    apply("format=detailed\ncolumns=title,album_artist,persistent_id");
    album_artist_tag = "The \xed\xa0\xbc\xed\xbd\x94";
    song(7);
    struct ended track = played();
    track.record.persistent_id[0] = 7;
    track.record.persistent_id[1] = 0;
    end(track);
    track.record.persistent_id[0] = 8;
    end(track);
    album_artist_tag = NULL;
    song(7);
    track.record.persistent_id[0] = 7;
    end(track);
    job_run();
    assert(!strcmp(text_of(report_name()), "title\talbum_artist\tpersistent_id\n"
                                           "A B C\tThe 🍔\t0000000000000007\n"
                                           "A B C\t\t0000000000000008\n"
                                           "A B C\t\t0000000000000007\n"));

    /* Turning the log on reads the song that plays. At boot no song is read. */
    album_artist_tag = "Band";
    album_artist.text[0] = 0;
    changed(RV_SETTING_KEY_ALL);
    assert(!album_artist.text[0]);
    changed(KEY_ENABLED);
    assert(!strcmp(album_artist.text, "Band"));
    album_artist_tag = NULL;
}

/* One field of the report with only the title. */
static const char *title_row(const char *title)
{
    static char row[2048];
    int which = file_index(report_name());
    uint32_t before = which < 0 ? 0 : sizes[which];
    struct ended track = played();
    track.text[RV_MEDIA_TEXT_TITLE] = title;
    end(track);
    job_run();
    which = file_index(report_name());
    if (!before)
        before = (uint32_t)strlen("title\n");
    memcpy(row, output_text[which] + before, sizes[which] - before);
    row[sizes[which] - before] = 0;
    return row;
}

static void test_texts(void)
{
    char tag[600];
    forget();
    apply("format=detailed\ncolumns=title");
    assert(!strcmp(title_row("🍔 \xed\xa0\xbc\xed\xbd\x94 \xed\xa0\xbc! \xed\xbd\x94"),
                   "🍔 🍔 �! �\n"));
    /* The cut at 255 bytes keeps whole characters. */
    memset(tag, 'x', 254);
    strcpy(tag + 254, "\xe2\x82\xac");
    assert(strlen(title_row(tag)) == 255);
    memset(tag, 'a', 252);
    strcpy(tag + 252, "\xed\xa0\xbc\xed\xbd\x94");
    const char *row = title_row(tag);
    assert(strlen(row) == 253 && row[251] == 'a');

    /* The longest texts leave room for every column. */
    memset(tag, 'x', sizeof tag - 1);
    tag[sizeof tag - 1] = 0;
    apply("format=detailed");
    struct ended track = played();
    for (unsigned i = 0; i < RV_TRACK_TEXT_COUNT; i++)
        track.text[i] = tag;
    end(track);
    job_run();
    const char *last = strchr(text_of("playback-v3.tsv"), '\n') + 1;
    unsigned tabs = 0;
    for (const char *c = last; *c; c++)
        tabs += *c == '\t';
    assert(tabs == PLAYBACK_LOG_COLUMN_COUNT - 1 && last[strlen(last) - 1] == '\n');

    /* A CSV report quotes a tag with a comma or a quote and doubles its quotes. The
     * scrobbler log keeps tabs. */
    forget();
    apply("format=both\ncolumns=title,artist");
    put(KEY_FILE_TYPE, FILE_CSV);
    changed(KEY_FILE_TYPE);
    track.text[RV_MEDIA_TEXT_TITLE] = track.text[RV_MEDIA_TEXT_ARTIST] =
        track.text[RV_MEDIA_TEXT_ALBUM] = "A, \"B\"\tC";
    end(track);
    job_run();
    assert(strstr(report_name(), ".csv"));
    assert(!strcmp(text_of(report_name()),
                   "title,artist\n\"A, \"\"B\"\"\tC\",\"A, \"\"B\"\"\tC\"\n"));
    assert(strstr(text_of(".scrobbler.log"), "A, \"B\" C\tA, \"B\" C\tA, \"B\" C\t"));
    /* The cut counts the doubled quotes and never splits one. */
    apply("format=detailed\ncolumns=title");
    memset(tag, '"', 300);
    tag[300] = 0;
    row = title_row(tag);
    assert(strlen(row) == 257 && row[0] == '"' && row[255] == '"' && row[256] == '\n');
}

int main(void)
{
    test_parser();
    test_columns();
    test_import();
    test_numbers();
    test_rows();
    test_settings();
    test_failures();
    test_album_artist();
    test_texts();
    store_clear();
    settings_ready = 1;
    changed(RV_SETTING_KEY_ALL);
    assert(!blocks && !listens && !locked);
    return 0;
}
