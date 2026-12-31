/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include "native.h"
#include "rv_api.h"
#include "columns.c"
#include "playback_log_config.c"
static uint32_t now_us, now_utc = 1700000000;

static uint32_t mock_ticks(void)
{
    return now_us;
}

static void mock_clock(void *p)
{
    (void)p;
}

static uint32_t mock_local(void *p, int f)
{
    (void)p;
    (void)f;
    return now_utc + 7200;
}

static uint32_t mock_mac(void *p, int f)
{
    (void)p;
    (void)f;
    return now_utc + 2082844800u;
}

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
#define osos_playback_clock mock_ticks
#define osos_clock_read mock_clock
#define osos_clock_seconds(p) mock_local(p, 1)
#define osos_clock_mac_seconds(p) mock_mac(p, 1)
static unsigned char player_data[0xb00] __attribute__((aligned(16)));
#define osos_player_get() ((struct osos_player *)player_data)
static uint32_t track_length = 180000;
#define osos_media_item_duration(i) (track_length)
#define osos_media_item_valid(i) (1)
#define osos_media_item_play_count(i) (2u)
#define osos_media_item_skip_count(i) (0u)
#define osos_media_item_track(i) (1u)
#define osos_media_item_disc(i) (1u)
#define osos_media_item_year(i) (2026u)
#define osos_media_item_bitrate(i) (256u)
#define osos_media_item_rating(i) (80u)
#define osos_playback_list_valid(p) (0)

static int flag(struct osos_player *p)
{
    (void)p;
    return 0;
}

#define osos_player_is_shuffled flag
#define osos_player_is_repeat_one flag
#define osos_player_is_repeat_all flag
static const char *tag = "A\tB\nC";
#define osos_native_string_init(s) ((void)(s))
#define osos_media_item_text(i, f, s) ((void)(i), (void)(f), (void)(s))
#define osos_native_string_assign_utf16(s, t, n) ((void)(s), (void)(t), (void)(n))
#define osos_native_string_data(s) (tag)
#define osos_native_string_destroy(s) ((void)(s))

enum { FILE_COUNT = 8 };

static char output[FILE_COUNT][8192];
static char filenames[FILE_COUNT][260] = {".scrobbler.log", "playback-v3.tsv"};
static uint32_t handles[FILE_COUNT][16], sizes[FILE_COUNT];
static int short_header, read_failure, read_error;

static int file_index(const char *path)
{
    for (int i = 0; i < FILE_COUNT; i++)
        if (!strcmp(filenames[i], path))
            return i;
    return -1;
}

static int handle_index(void *h)
{
    for (int i = 0; i < FILE_COUNT; i++)
        if (h == handles[i])
            return i;
    assert(0);
    return -1;
}

static int mock_open(const struct osos_path *p, uint32_t mode, void **h)
{
    int which = file_index(p->text);
    if (mode == 1 && read_failure)
        return 1;
    if (mode == 1 && which < 0)
        return (int)FileError_NotFound;
    if (which < 0) {
        for (which = 0; which < FILE_COUNT && filenames[which][0]; which++) {
        }
        assert(which < FILE_COUNT);
        strcpy(filenames[which], p->text);
        memset(output[which], 0, sizeof output[which]);
        sizes[which] = 0;
    }
    *h = handles[which];
    handles[which][8] = sizes[which];
    return 0;
}

static int mock_write(void *h, const void *data, uint32_t n, uint32_t *written)
{
    int which = handle_index(h);
    if (short_header)
        n--;
    assert(sizes[which] + n < sizeof(output[which]));
    memcpy(output[which] + sizes[which], data, n);
    sizes[which] += n;
    *written = n;
    return 0;
}

static int mock_read(void *h, void *p, uint32_t n, uint32_t *r)
{
    int which = handle_index(h);
    *r = n < sizes[which] ? n : sizes[which];
    memcpy(p, output[which], *r);
    if (read_error)
        return read_error;
    return *r ? 0 : (int)FileError_EndOfFile;
}

static int mock_seek(void *h, uint64_t n, int w)
{
    (void)h;
    (void)n;
    (void)w;
    return 0;
}

#define osos_file_open mock_open
#define osos_file_write mock_write
#define osos_file_read mock_read
#define osos_file_close(h) ((void)(h))
#define osos_file_seek mock_seek

/* Event order of the import: settings writes, flushes and deletes. */
static char events[64];
static unsigned event_count;

static void event(char c)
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
    event('D');
    return 0;
}

#define osos_file_delete mock_delete
/* Weak like the optional.h of the build, so the tests against NULL stay. */
#pragma weak reprise_legacy_preference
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

/* The header and the file name a row under the staged settings goes with. */
static char report_header[PLAYBACK_LOG_HEADER_MAX];

static const char *report_name(void)
{
    static char name[PLAYBACK_LOG_NAME_MAX];
    uint32_t size =
        playback_log_header(&staging.layout, staging.csv ? ',' : '\t', report_header);
    playback_log_file_name(&staging.layout, report_header, size, staging.csv, name);
    return name;
}

static int allocation_fails;

void *rv_alloc(rv_extension_handle ext, uint32_t bytes)
{
    (void)ext;
    assert(bytes == sizeof *buffers);
    static struct buffers block;
    return allocation_fails ? NULL : memset(&block, 0, sizeof block);
}

enum { FINISH, COMPLETE };

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    struct track_session *s = osos_player_get()->current;
    if ((uintptr_t)next == COMPLETE) {
        if (s->state == 4)
            s->state = 5;
    } else if (s->state != 5) {
        s->state = 6;
    }
    return 0;
}

/* The settings store: ints by key, the order blob, and the declared fallbacks. */
static int32_t stored[KEY_FILE_TYPE + 1];
static uint8_t has[KEY_FILE_TYPE + 1];
static uint8_t stored_order[PLAYBACK_LOG_COLUMN_COUNT];
static uint32_t legacy_switch;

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

int32_t rv_setting_get_int(rv_extension_handle ext, uint16_t key)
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
    event('0' + key);
    changed(key);
    return 0;
}

void rv_setting_flush(void)
{
    event('F');
}

void rv_ui_refresh(rv_extension_handle ext, const char *screen)
{
    (void)ext;
    (void)screen;
}

void rv_ui_select(rv_extension_handle ext, const char *screen, uint32_t row)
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

uint32_t(reprise_legacy_preference)(uint32_t key, void *data, uint32_t capacity)
{
    assert(key == 0x474f4c50 && capacity == sizeof legacy_switch);
    memcpy(data, &legacy_switch, sizeof legacy_switch);
    return legacy_switch ? sizeof legacy_switch : 0;
}

const void *rv_extension_service(const char *id)
{
    assert(!strcmp(id, ALBUM_ARTISTS_ID));
    return NULL;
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
    load_order();
    configure();
}

static void cfg_file(int slot, const char *path, const char *text)
{
    strcpy(filenames[slot], path);
    strcpy(output[slot], text);
    sizes[slot] = (uint32_t)strlen(text);
}

/* The first load of the extension on a store with nothing in it. */
static void first_load(void)
{
    settings_ready = 0;
    changed(RV_SETTING_KEY_ALL);
}

static unsigned count(const char *p, unsigned n, char c)
{
    unsigned v = 0;
    for (unsigned i = 0; i < n; i++)
        v += p[i] == c;
    return v;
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
    assert(!strcmp(events, "156342FD") && file_index("/Reprise/playback-log.cfg") < 0);
    assert(stored[KEY_FORMAT] == FORMAT_BOTH && stored[KEY_PODCASTS] == 1 &&
           stored[KEY_AUDIOBOOKS] == 0 && stored[KEY_ENABLED] == 0);
    uint32_t mask = 0;
    for (unsigned i = 0; i < sizeof readme_columns; i++)
        mask |= bit(readme_columns[i]);
    assert((uint32_t)stored[KEY_COLUMNS] == playback_log_setting_from_mask(mask));
    assert(!memcmp(stored_order, readme_columns, sizeof readme_columns));
    assert(!strcmp(report_name(), "playback-v3-86549DAA.tsv"));
    assert(!strncmp(report_header, readme_header, strlen(readme_header)));
    assert(staging.outputs == 3 && staging.podcasts && !staging.audiobooks);

    /* With both files, /Reprise wins and both go. */
    store_clear();
    cfg_file(2, config_paths[1], "format=detailed");
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    first_load();
    assert(!strcmp(events, "1562FDD") && stored[KEY_FORMAT] == FORMAT_BOTH);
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
    assert(!strcmp(events, "1562FD") && file_index(config_paths[1]) < 0);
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
    assert(!strcmp(events, "15642FD") && !has[KEY_COLUMNS] && has[KEY_ORDER]);
    assert(stored_order[0] == PLAYBACK_LOG_COLUMN_SESSION &&
           stored_order[1] == PLAYBACK_LOG_COLUMN_VERSION &&
           stored_order[2] == PLAYBACK_LOG_COLUMN_END_UTC);
    assert(staging.layout.count == PLAYBACK_LOG_COLUMN_COUNT &&
           strcmp(report_name(), "playback-v3.tsv"));

    /* No cfg: only the marker. */
    store_clear();
    first_load();
    assert(!strcmp(events, "12F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);

    /* A cfg that fails to read stays, and the next load tries again. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    read_error = -1;
    first_load();
    read_error = 0;
    assert(!strcmp(events, "1") && !has[KEY_FORMAT]);
    assert(file_index("/Reprise/playback-log.cfg") == 3);
    first_load();
    assert(!strcmp(events, "1562FD") && stored[KEY_FORMAT] == FORMAT_BOTH);
    assert(file_index("/Reprise/playback-log.cfg") < 0);

    /* An empty cfg imports the defaults and goes. */
    store_clear();
    cfg_file(3, "/Reprise/playback-log.cfg", "");
    first_load();
    assert(!strcmp(events, "1562FD") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") < 0);

    /* A cfg over 1 KiB gives the defaults and stays, as before. */
    store_clear();
    char big[PLAYBACK_LOG_CONFIG_MAX + 2];
    memset(big, '#', sizeof big - 1);
    big[sizeof big - 1] = 0;
    memcpy(big, "format=both\n", 12);
    cfg_file(3, "/Reprise/playback-log.cfg", big);
    first_load();
    assert(!strcmp(events, "12F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") == 3);

    /* A cfg that fails to open stays, and the next load tries again; the old path's
     * file is not read in its place. */
    store_clear();
    cfg_file(2, config_paths[1], "format=detailed");
    cfg_file(3, "/Reprise/playback-log.cfg", "format=both");
    read_failure = 1;
    first_load();
    read_failure = 0;
    assert(!strcmp(events, "1") && !has[KEY_FORMAT]);
    assert(file_index(config_paths[0]) == 3 && file_index(config_paths[1]) == 2);
    filenames[2][0] = 0;

    /* After Reset All Settings, a cfg left on disk is not imported. */
    store_clear();
    settings_ready = 1;
    changed(RV_SETTING_KEY_ALL);
    assert(!strcmp(events, "12F") && stored[KEY_FORMAT] == FORMAT_SCROBBLER);
    assert(file_index("/Reprise/playback-log.cfg") == 3);

    /* The old firmware switch moves to Enabled on the first load only. */
    store_clear();
    filenames[3][0] = 0;
    legacy_switch = 1;
    assert(!buffers); /* off takes no memory */
    first_load();
    assert(stored[KEY_ENABLED] == 1 && enabled && buffers);
    store_clear();
    settings_ready = 1;
    changed(RV_SETTING_KEY_ALL);
    assert(has[KEY_ENABLED] && stored[KEY_ENABLED] == 0 && !enabled);
    legacy_switch = 0;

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
    assert(!strcmp(events, "1") && !has[KEY_FORMAT] && import_due);
    put(KEY_FORMAT, FORMAT_DETAILED);
    changed(KEY_FORMAT); /* still no memory */
    assert(import_due && file_index("/Reprise/playback-log.cfg") == 3);
    module_fails = 0;
    put(KEY_AUDIOBOOKS, 1);
    changed(KEY_AUDIOBOOKS);
    assert(!import_due && file_index("/Reprise/playback-log.cfg") < 0);
    assert(!strcmp(events, "15FD") && stored[KEY_FORMAT] == FORMAT_DETAILED &&
           stored[KEY_PODCASTS] == 1 && stored[KEY_AUDIOBOOKS] == 1);
    assert(staging.outputs == 2 && staging.podcasts && staging.audiobooks);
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

int main(void)
{
    test_parser();
    test_columns();
    test_import();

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

    struct track_session track = {.state = 4};
    struct osos_player *player = osos_player_get();
    player->current = &track;
    player_data[0x93d] = 1;
    /* No memory for the row leaves logging off. */
    buffers = NULL;
    allocation_fails = 1;
    apply("format=both");
    assert(!enabled && !buffers);
    allocation_fails = 0;
    apply("format=both");
    assert(enabled && buffers);
    observe(player);
    assert(listening.started && listening.start_utc == now_utc);
    now_us += 10000000;
    observe(player);
    assert(listening.listened_ms == 10000);
    player_data[0x93d] = 2;
    observe(player);
    now_us += 30000000;
    observe(player);
    assert(listening.listened_ms == 10000);
    player_data[0x93d] = 1;
    observe(player);
    now_us += 10000000;
    observe(player);
    assert(listening.listened_ms == 20000);
    player_data[0x93e] = 1;
    observe(player);
    now_us += 20000000;
    observe(player);
    assert(listening.listened_ms == 20000);
    player_data[0x93e] = 0;
    observe(player);
    now_us += 10000000;
    finish(&track, 170000, ENDED_SKIP, (void *)FINISH);
    assert(listening.listened_ms == 30000 && listening.finalized);
    assert(strstr(output[0], "\t180\tS\t1700000000\t\n"));
    assert(count(output[0], sizes[0], '\t') == 7);
    assert(strstr(output[1], "\t30000\t180000\t16\tskip\t"));
    assert(strstr(output[1], "\t1700000000\t170000\n"));
    uint32_t before = sizes[0];
    finish(&track, 170000, ENDED_SKIP, (void *)FINISH);
    assert(sizes[0] == before);

    /* Repeat one reuses the native session and still starts a fresh play. */
    track.state = 4;
    now_utc += 300;
    observe(player);
    assert(listening.listened_ms == 0 && listening.start_utc == now_utc);
    now_us += 180000000;
    on_complete(&track, (void *)COMPLETE);
    assert(strstr(output[0], "\t180\tL\t1700000300\t\n"));
    before = sizes[0];
    finish(&track, track_length, ENDED_CHANGE, (void *)FINISH);
    assert(sizes[0] == before);
    track.state = 4;
    observe(player);
    assert(listening.listened_ms == 0);
    listening.last_tick = UINT32_MAX - 999;
    tick(1000);
    assert(listening.listened_ms == 2);
    for (int i = 0; i < 20; i++)
        tick(listening.last_tick + 999);
    assert(listening.listened_ms == 21 && listening.remainder == 980);

    char tagbuf[4096];
    memset(tagbuf, 'x', sizeof(tagbuf) - 1);
    tagbuf[4095] = 0;
    tag = tagbuf;
    listening.listened_ms = 1000;
    log_session(&track.item, 4, 1000, ENDED_CHANGE, 0, 0);
    assert(count(buffers->line.data, buffers->line.size, '\t') == 31 &&
           buffers->line.data[buffers->line.size - 1] == '\n');
    assert(buffers->line.size < sizeof(buffers->line.data));
    memset(tagbuf, 'x', 254);
    memcpy(tagbuf + 254, "\xe2\x82\xac", 4);
    buffers->line.size = 0;
    field_text(tagbuf);
    assert(buffers->line.size == 255 && buffers->line.data[254] == '\t');
    tag = "A\tB\nC";

    /* The old README's list appends to the report RepriseOS started for it. */
    cfg_file(4, "playback-v3-86549DAA.tsv", readme_header);
    strcat(output[4], "1699999000\tX\tX\tX\t1\t2\tend\n");
    sizes[4] = (uint32_t)strlen(output[4]);
    uint32_t started = sizes[4];
    apply("format=both\ncolumns=start_utc,artist,album,title,listened_ms,length_ms,"
          "ended");
    before = sizes[0];
    listening.start_utc = 1700000000;
    listening.listened_ms = 30000;
    log_session(&track.item, 4, 170000, ENDED_SKIP, 0, 0);
    assert(!strcmp(buffers->name, "playback-v3-86549DAA.tsv"));
    const char *row = "1700000000\tA B C\tA B C\tA B C\t30000\t180000\tskip\n";
    assert(sizes[4] == started + strlen(row));
    assert(!memcmp(output[4] + started, row, strlen(row)));
    assert(count(output[0] + before, sizes[0] - before, '\t') == 7);
    assert(strstr(output[0] + before, "\t180\tS\t1700000000\t\n"));
    log_session(&track.item, 4, 170000, ENDED_SKIP, 0, 0);
    assert(count(output[4], sizes[4], '\n') == 4);
    uint32_t preserved = sizes[4];
    apply("format=detailed\ncolumns=title,artist");
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    int reordered = file_index(buffers->name);
    assert(reordered != 4 && sizes[4] == preserved);
    assert(!strcmp(output[reordered], "title\tartist\nA B C\tA B C\n"));
    apply("format=detailed\ncolumns=title");
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    int single = file_index(buffers->name);
    assert(!strcmp(output[single], "title\nA B C\n"));
    /* A conflicting or unreadable header leaves the file intact until the settings
     * change. */
    output[single][0] = 'X';
    preserved = sizes[single];
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    assert(sizes[single] == preserved && (failed_outputs & PLAYBACK_LOG_DETAILED));
    output[single][0] = 't';
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    assert(sizes[single] == preserved);
    configure();
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    assert(sizes[single] == preserved + 6 && !failed_outputs);
    preserved = sizes[single];
    read_failure = 1;
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    assert(sizes[single] == preserved && (failed_outputs & PLAYBACK_LOG_DETAILED));
    read_failure = 0;

    /* A CSV report quotes a tag with a comma or a quote and doubles its quotes. The
     * scrobbler log keeps tabs. */
    tag = "A, \"B\"\tC";
    apply("format=both\ncolumns=title,artist");
    put(KEY_FILE_TYPE, FILE_CSV);
    configure();
    before = sizes[0];
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    int csv = file_index(buffers->name);
    assert(!strcmp(buffers->name + strlen(buffers->name) - 4, ".csv"));
    assert(!strcmp(output[csv],
                   "title,artist\n\"A, \"\"B\"\"\tC\",\"A, \"\"B\"\"\tC\"\n"));
    assert(strstr(output[0] + before, "A, \"B\" C\tA, \"B\" C\tA, \"B\" C\t"));
    tag = "🍔 \xed\xa0\xbc\xed\xbd\x94 \xed\xa0\xbc! \xed\xbd\x94";
    const char *fixed = "🍔 🍔 �! �";
    before = sizes[0];
    log_session(&track.item, 4, 1, ENDED_CHANGE, 0, 0);
    assert(strstr(output[0] + before, fixed) && strstr(output[csv], fixed));
    separator = '\t';
    buffers->line.size = 0;
    datetime(1700007200, '-', ' ');
    datetime(951782399, 0, '-');
    assert(!memcmp(buffers->line.data, "2023-11-15 00:13:2020000228-235959",
                   buffers->line.size) && buffers->line.size == 34);
    buffers->line.size = 0;
    field_media_text(&track.item, OSOS_MEDIA_TITLE);
    assert(buffers->line.size == strlen(fixed) + 1 &&
           !memcmp(buffers->line.data, fixed, strlen(fixed)));
    memset(tagbuf, 'a', 252);
    strcpy(tagbuf + 252, "\xed\xa0\xbc\xed\xbd\x94");
    tag = tagbuf;
    buffers->line.size = 0;
    field_media_text(&track.item, OSOS_MEDIA_TITLE);
    assert(buffers->line.size == 253 && buffers->line.data[252] == '\t');
    separator = ',';
    /* The 255-byte cut counts the doubled quotes and never splits one. */
    memset(tagbuf, '"', 300);
    tagbuf[300] = 0;
    buffers->line.size = 0;
    field_text(tagbuf);
    assert(buffers->line.size == 257 && buffers->line.data[0] == '"' &&
           buffers->line.data[255] == '"' && buffers->line.data[256] == ',');
    tag = "A\tB\nC";
    put(KEY_FILE_TYPE, FILE_TSV);

    sizes[0] = 0;
    short_header = 1;
    scrobble(&track.item, track_length, 1000);
    assert(sizes[0] == sizeof(scrobbler_header) - 2);
    short_header = 0;
    scrobble(&track.item, track_length, 1000);
    assert(sizes[0] == sizeof(scrobbler_header) - 2);
    put(KEY_ENABLED, 0);
    changed(KEY_ENABLED);
    assert(!enabled && !listening.running && !listening.started);
    uint32_t elapsed = listening.listened_ms;
    now_us += 1000000;
    observe(player);
    assert(listening.listened_ms == elapsed);
    return 0;
}
