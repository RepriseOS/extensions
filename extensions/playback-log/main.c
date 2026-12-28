/* SPDX-License-Identifier: GPL-3.0-only */
#include "../album-artists/service.h"
#include "../shared/utf8.h"
#include "columns.h"
#include "native.h"
#include "playback_log_config.h"
#include "rv_events.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_menus.h"
#include "rv_ui.h"

rv_extension_handle self; /* not static: the host test's generated header declares it */

enum {
    KEY_ENABLED = 1,
    KEY_FORMAT,
    KEY_COLUMNS,
    KEY_ORDER,
    KEY_PODCASTS,
    KEY_AUDIOBOOKS,
    KEY_FILE_TYPE,
};

/* Format values; the outputs are the value plus one. */
enum { FORMAT_SCROBBLER, FORMAT_DETAILED, FORMAT_BOTH };
/* File Type values for the detailed report. */
enum { FILE_TSV, FILE_CSV };

#define LOG_VERSION "3"
#define NO_ROW 0xff

/* `save` runs on the core's file task and everything else on the UI task. */

/* What the settings ask for. */
static struct output {
    uint8_t outputs, podcasts, audiobooks, csv;
    struct playback_log_layout layout;
} output;

static uint8_t enabled;
static uint8_t order[PLAYBACK_LOG_COLUMN_COUNT];

/* A file rows go to. It lives while `reports` holds it or rows wait for it. */
struct report {
    uint32_t rows;
    uint32_t header_bytes;
    /* `save` sets it for a file with another header and for a failed write. The
     * file gets no more rows until the settings change. */
    volatile uint8_t failed;
    uint8_t logged;
    char name[1 + PLAYBACK_LOG_NAME_MAX];
    char header[PLAYBACK_LOG_HEADER_MAX];
};

enum { SCROBBLER, DETAILED, REPORT_COUNT };
static struct report *reports[REPORT_COUNT];

struct row {
    struct row *next;
    struct report *report;
    uint32_t bytes;
    char text[];
};

struct queue {
    struct row *first, **last;
};

/* The UI task adds to `waiting`, and `save` takes all of it. `written` goes the
 * other way. */
static struct queue waiting = {NULL, &waiting.first}, written = {NULL, &written.first};
static uint32_t waiting_bytes;

/* More text than this does not wait for the disk. */
enum { WAITING_MOST = 16 * 1024 };

/* The texts of one track and the row built from them. */
struct work {
    char texts[RV_TRACK_TEXTS_BYTES];

    struct {
        char data[2048];
        unsigned size;
    } line;
};
static struct work *work;

/* The Album Artist of the song that plays, for the row it gets when it ends. */
static struct {
    uint32_t persistent_id[2];
    char text[256];
} album_artist;

static const char scrobbler_path[] = "/.scrobbler.log";
static const char scrobbler_header[] =
    "#AUDIOSCROBBLER/1.1\n#TZ/UTC\n#CLIENT/RepriseOS\n";
/* The config files of earlier versions, imported once. */
static const char *const config_paths[] = {
    "/Reprise/playback-log.cfg",
    "iPod_Control\\Device\\playback-log.cfg",
};

static char session[16];

/* Ends each field of the row being built: a tab, or a comma in a CSV report. */
static char separator;

static void raw(char c)
{
    if (work->line.size + 1 < sizeof(work->line.data))
        work->line.data[work->line.size++] = c;
}

static void append(const char *text)
{
    /* A CSV field holding a comma or a quote goes in quotes, with its quotes doubled. */
    int quoted = 0;
    for (unsigned i = 0; separator == ',' && text[i] && !quoted; i++)
        quoted = text[i] == ',' || text[i] == '"';
    /* Six tag fields must leave room for the remaining columns and newline, so a tag
     * keeps 255 bytes, doubled quotes included. */
    unsigned count = 0, bytes = 0;
    while (text[count]) {
        unsigned size = quoted && text[count] == '"' ? 2 : 1;
        if (bytes + size > 255)
            break;
        bytes += size;
        count++;
    }
    if (text[count])
        while (count && ((unsigned char)text[count] & 0xc0) == 0x80)
            count--;
    if (quoted)
        raw('"');
    for (unsigned i = 0; i < count; i++) {
        char c = text[i];
        /* Keep each row on one line and each field between its separators. */
        if (c == '\n' || c == '\r' || (c == '\t' && separator == '\t'))
            c = ' ';
        if (quoted && c == '"')
            raw('"');
        raw(c);
    }
    if (quoted)
        raw('"');
}

static void decimal(uint32_t value, unsigned width)
{
    char digits[11];
    unsigned start = sizeof(digits) - 1;
    digits[start] = 0;
    do {
        digits[--start] = '0' + value % 10;
        value /= 10;
    } while (value || sizeof(digits) - 1 - start < width);
    append(digits + start);
}

/* Eight uppercase hex digits, as iTunes writes persistent IDs. */
static void hex(uint32_t value)
{
    for (int shift = 28; shift >= 0; shift -= 4)
        raw("0123456789ABCDEF"[(value >> shift) & 15]);
}

static void field_number(uint32_t value)
{
    decimal(value, 1);
    raw(separator);
}

static void field_text(const char *text)
{
    append(text);
    raw(separator);
}

static uint32_t text_bytes(const char *text)
{
    const uint8_t *t = (const uint8_t *)text;
    uint32_t n = strlen(text);
    /* The core cuts a text at a character. That can leave the first half of a
     * character that Apple stores as two. */
    if (n >= RV_TRACK_TEXT_MAX - 6 && t[n - 3] == 0xed && (t[n - 2] & 0xf0) == 0xa0)
        n -= 3;
    return n;
}

static void field_track_text(const struct rv_track_ended *track,
                             enum rv_track_text which)
{
    const char *text = work->texts + track->text[which];
    char clean[RV_TRACK_TEXT_MAX];
    utf8_clean(clean, sizeof clean, text, text_bytes(text));
    field_text(clean);
}

/* "YYYY-MM-DD HH:MM:SS" from seconds since 1970 (Howard Hinnant's civil date). */
static void datetime(uint32_t seconds, char date_separator, char middle)
{
    uint32_t days = seconds / 86400, rest = seconds % 86400;
    uint32_t z = days + 719468, era = z / 146097, doe = z - era * 146097;
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    uint32_t day = doy - (153 * mp + 2) / 5 + 1, month = mp < 10 ? mp + 3 : mp - 9;
    decimal(yoe + era * 400 + (month <= 2), 4);
    if (date_separator)
        raw(date_separator);
    decimal(month, 2);
    if (date_separator)
        raw(date_separator);
    decimal(day, 2);
    raw(middle);
    decimal(rest / 3600, 2);
    if (date_separator)
        raw(':');
    decimal(rest / 60 % 60, 2);
    if (date_separator)
        raw(':');
    decimal(rest % 60, 2);
}

static void utc_offset(uint32_t local, uint32_t utc)
{
    int32_t minutes = ((int32_t)(local - utc)) / 60;
    raw(minutes < 0 ? '-' : '+');
    if (minutes < 0)
        minutes = -minutes;
    decimal((uint32_t)minutes / 60, 2);
    raw(':');
    decimal((uint32_t)minutes % 60, 2);
    raw(separator);
}

static void push(struct queue *to, struct row *first, struct row **last)
{
    *last = NULL;
    uint32_t irq = rv_irq_save();
    *to->last = first;
    to->last = last;
    rv_irq_restore(irq);
}

static struct row *take(struct queue *from)
{
    uint32_t irq = rv_irq_save();
    struct row *first = from->first;
    from->first = NULL;
    from->last = &from->first;
    rv_irq_restore(irq);
    return first;
}

/* Opens a report at its end. A new one gets its header. One with another header
 * was replaced over USB or shares the hash in its name, and stays as it is. Other
 * programs write .scrobbler.log with a header of their own. */
static struct rv_file *report_open(struct report *report)
{
    struct rv_file *file;
    char found[128];
    uint32_t size = 0, got;
    int result = rv_file_open(self, report->name, RV_FILE_WRITE, &file);
    if (result != RV_OK) {
        rv_log_warn(self, "%s: open failed with %d", report->name, result);
        return NULL;
    }
    int ok = rv_file_size(self, file, &size) == RV_OK;
    if (ok && !size) {
        ok = rv_file_write(self, file, report->header, report->header_bytes) == RV_OK;
        size = report->header_bytes;
    } else if (ok && strcmp(report->name, scrobbler_path)) {
        for (uint32_t at = 0; ok && at < report->header_bytes; at += got) {
            uint32_t n = report->header_bytes - at;
            if (n > sizeof found)
                n = sizeof found;
            ok = rv_file_read(self, file, found, n, &got) == RV_OK && got == n &&
                 !memcmp(found, report->header + at, n);
        }
    }
    if (ok && rv_file_seek(self, file, size) == RV_OK)
        return file;
    report->failed = 1;
    rv_file_close(self, file);
    return NULL;
}

/* Runs on the core's file task. Rows of one report in a row share an open file. */
static int save(void *arg)
{
    (void)arg;
    struct row *first = take(&waiting), **last = NULL;
    struct report *open = NULL;
    struct rv_file *file = NULL;
    for (struct row *row = first; row; row = row->next) {
        last = &row->next;
        if (row->report != open) {
            rv_file_close(self, file);
            open = row->report;
            file = open->failed ? NULL : report_open(open);
        }
        /* A partial row cannot be retried without duplicating its prefix. */
        if (file && !open->failed &&
            rv_file_write(self, file, row->text, row->bytes) != RV_OK)
            open->failed = 1;
    }
    rv_file_close(self, file);
    if (first)
        push(&written, first, last);
    return 0;
}

/* Frees a report that no row waits for and the settings no longer use. */
static void report_drop(struct report *report)
{
    if (report && !report->rows && report != reports[SCROBBLER] &&
        report != reports[DETAILED])
        rv_free(self, report);
}

static void saved(void *arg, int result)
{
    (void)arg;
    (void)result;
    for (struct row *row = take(&written), *next; row; row = next) {
        struct report *report = row->report;
        next = row->next;
        waiting_bytes -= row->bytes;
        rv_free(self, row);
        report->rows--;
        if (report->failed && !report->logged) {
            report->logged = 1;
            rv_log_error(self, "%s: no more rows until the settings change",
                         report->name);
        }
        report_drop(report);
    }
}

/* Queues the row in `work`. */
static void row_add(struct report *report)
{
    uint32_t bytes = work->line.size;
    struct row *row =
        report && !report->failed ? rv_alloc(self, sizeof *row + bytes) : NULL;
    if (!row)
        return;
    row->report = report;
    row->bytes = bytes;
    memcpy(row->text, work->line.data, bytes);
    report->rows++;
    waiting_bytes += bytes;
    push(&waiting, row, &row->next);
    rv_file_async(
        self, waiting_bytes > WAITING_MOST ? RV_FILE_WHEN_NOW : RV_FILE_WHEN_DISK_RUNS,
        save, saved, NULL);
}

static int qualified(uint32_t length, uint32_t listened)
{
    uint32_t threshold = length / 2 + length % 2;
    if (threshold > 240000)
        threshold = 240000;
    return length > 30000 && listened >= threshold;
}

/* floor(listened * 100 / length) without 64-bit division, which pulls in a
 * libgcc ARM-to-Thumb veneer that rvx-pack does not relocate. */
static uint32_t percent_listened(uint32_t listened, uint32_t length)
{
    if (!length)
        return 0;
    uint32_t whole = listened / length;
    uint32_t rem = listened % length;
    uint64_t scaled = ((uint64_t)rem << 6) + ((uint64_t)rem << 5) +
                      ((uint64_t)rem << 2);
    uint64_t step = (uint64_t)length << 6;
    uint32_t frac = 0;
    for (uint32_t bit = 64; bit; bit >>= 1) {
        if (scaled >= step) {
            scaled -= step;
            frac |= bit;
        }
        step >>= 1;
    }
    return whole * 100 + frac;
}

static void scrobble(const struct rv_track_ended *track)
{
    work->line.size = 0;
    separator = '\t';
    field_track_text(track, RV_TRACK_TEXT_ARTIST);
    field_track_text(track, RV_TRACK_TEXT_ALBUM);
    field_track_text(track, RV_TRACK_TEXT_TITLE);
    field_number(track->track);
    field_number(track->length_ms / 1000);
    field_text(qualified(track->length_ms, track->listened_ms) ? "L" : "S");
    field_number(track->start_utc);
    raw('\n');
    row_add(reports[SCROBBLER]);
}

static void detailed_column(unsigned column, const struct rv_track_ended *track)
{
    switch (column) {
    case PLAYBACK_LOG_COLUMN_VERSION:
        field_text(LOG_VERSION);
        break;
    case PLAYBACK_LOG_COLUMN_SESSION:
        field_text(session);
        break;
    case PLAYBACK_LOG_COLUMN_END_UTC:
        field_number(track->end_utc);
        break;
    case PLAYBACK_LOG_COLUMN_UTC_OFFSET:
        utc_offset(track->end_local, track->end_utc);
        break;
    case PLAYBACK_LOG_COLUMN_START_LOCAL:
        datetime(track->start_local, '-', ' ');
        raw(separator);
        break;
    case PLAYBACK_LOG_COLUMN_END_LOCAL:
        datetime(track->end_local, '-', ' ');
        raw(separator);
        break;
    case PLAYBACK_LOG_COLUMN_LISTENED_MS:
        field_number(track->listened_ms);
        break;
    case PLAYBACK_LOG_COLUMN_LENGTH_MS:
        field_number(track->length_ms);
        break;
    case PLAYBACK_LOG_COLUMN_PERCENT:
        field_number(percent_listened(track->listened_ms, track->length_ms));
        break;
    case PLAYBACK_LOG_COLUMN_ENDED:
        field_text(track->ending == RV_TRACK_ENDING_END    ? "end"
                   : track->ending == RV_TRACK_ENDING_SKIP ? "skip"
                                                           : "change");
        break;
    case PLAYBACK_LOG_COLUMN_APPLE:
        field_text(track->counted                       ? "played"
                   : track->skips > track->skips_before ? "skipped"
                                                        : "none");
        break;
    case PLAYBACK_LOG_COLUMN_ARTIST:
        field_track_text(track, RV_TRACK_TEXT_ARTIST);
        break;
    case PLAYBACK_LOG_COLUMN_ALBUM_ARTIST:
        field_text(track->persistent_id[0] == album_artist.persistent_id[0] &&
                           track->persistent_id[1] == album_artist.persistent_id[1]
                       ? album_artist.text
                       : "");
        break;
    case PLAYBACK_LOG_COLUMN_ALBUM:
        field_track_text(track, RV_TRACK_TEXT_ALBUM);
        break;
    case PLAYBACK_LOG_COLUMN_TITLE:
        field_track_text(track, RV_TRACK_TEXT_TITLE);
        break;
    case PLAYBACK_LOG_COLUMN_TRACK:
        field_number(track->track);
        break;
    case PLAYBACK_LOG_COLUMN_DISC:
        field_number(track->disc);
        break;
    case PLAYBACK_LOG_COLUMN_YEAR:
        field_number(track->year);
        break;
    case PLAYBACK_LOG_COLUMN_GENRE:
        field_track_text(track, RV_TRACK_TEXT_GENRE);
        break;
    case PLAYBACK_LOG_COLUMN_COMPOSER:
        field_track_text(track, RV_TRACK_TEXT_COMPOSER);
        break;
    case PLAYBACK_LOG_COLUMN_BITRATE:
        field_number(track->bitrate);
        break;
    case PLAYBACK_LOG_COLUMN_SAMPLE_RATE:
        field_number(track->sample_rate);
        break;
    case PLAYBACK_LOG_COLUMN_RATING:
        field_number(track->rating / 20);
        break;
    case PLAYBACK_LOG_COLUMN_PLAY_COUNT:
        field_number(track->plays);
        break;
    case PLAYBACK_LOG_COLUMN_SKIP_COUNT:
        field_number(track->skips);
        break;
    case PLAYBACK_LOG_COLUMN_SHUFFLE:
        field_text(track->shuffle ? "on" : "off");
        break;
    case PLAYBACK_LOG_COLUMN_REPEAT:
        field_text(track->repeat == 1 ? "one" : track->repeat == 2 ? "all" : "off");
        break;
    case PLAYBACK_LOG_COLUMN_QUEUE_POS:
        field_number(track->queue_position);
        break;
    case PLAYBACK_LOG_COLUMN_QUEUE_LEN:
        field_number(track->queue_length);
        break;
    case PLAYBACK_LOG_COLUMN_PERSISTENT_ID:
        hex(track->persistent_id[1]);
        hex(track->persistent_id[0]);
        raw(separator);
        break;
    case PLAYBACK_LOG_COLUMN_START_UTC:
        field_number(track->start_utc);
        break;
    case PLAYBACK_LOG_COLUMN_POSITION_MS:
        field_number(track->position_ms);
        break;
    }
}

static void track_log(const struct rv_track_ended *track)
{
    if (!track->listened_ms ||
        !playback_log_includes(track->media_kind, output.podcasts, output.audiobooks))
        return;
    if (output.outputs & PLAYBACK_LOG_SCROBBLER)
        scrobble(track);
    if (!(output.outputs & PLAYBACK_LOG_DETAILED))
        return;
    work->line.size = 0;
    separator = output.csv ? ',' : '\t';
    if (!session[0]) {
        datetime(track->end_local, 0, '-');
        memcpy(session, work->line.data, sizeof session - 1);
        work->line.size = 0;
    }
    for (unsigned i = 0; i < output.layout.count; i++)
        detailed_column(output.layout.columns[i], track);
    work->line.data[work->line.size - 1] = '\n';
    row_add(reports[DETAILED]);
}

/* Without memory the records stay in the core for the next event. */
static void tracks_read(void)
{
    struct rv_track_ended track = {.size = sizeof track};
    uint32_t lost = 0;
    work = rv_alloc(self, sizeof *work);
    if (!work)
        return;
    while (rv_event_track_ended(self, &track, work->texts, sizeof work->texts, &lost) ==
           RV_OK) {
        if (lost)
            rv_log_warn(self, "%u tracks were not read in time", (unsigned)lost);
        track_log(&track);
        track.size = sizeof track;
    }
    rv_free(self, work);
    work = NULL;
}

/* Keeps the Album Artist of the song that plays. Its record can be gone when the
 * track's end arrives. */
static void album_artist_read(void)
{
    const struct album_artists_service *albums = rv_extension_service(ALBUM_ARTISTS_ID);
    struct osos_native_string string;
    uint16_t text[255];
    uint32_t units = 0;
    album_artist.persistent_id[0] = album_artist.persistent_id[1] = 0;
    album_artist.text[0] = 0;
    if (!albums)
        return;
    void *player = rv_player_lock();
    void *track = RV_FIELD(player, MediaPlayer_current_track, void *);
    const void *record =
        track ? RV_FIELD(track, MediaTrack_record, const void *) : NULL;
    if (record) {
        const uint32_t *id =
            (const uint32_t *)((const uint8_t *)record + MediaRecord_dbid);
        album_artist.persistent_id[0] = id[0];
        album_artist.persistent_id[1] = id[1];
        units = albums->read(record, text, 255);
    }
    rv_player_unlock(player);
    osos_native_string_init(&string);
    osos_native_string_assign_utf16(&string, text, units);
    const char *utf8 = osos_native_string_data(&string);
    if (utf8)
        utf8_clean(album_artist.text, sizeof album_artist.text, utf8, strlen(utf8));
    osos_native_string_destroy(&string);
}

/* A burst brings TRACK_ENDED before SONG, so the Album Artist is still that of the
 * track that ended. */
static void event(uint32_t event, uint32_t value)
{
    (void)value;
    if (event == RV_EVENT_TRACK_ENDED)
        tracks_read();
    else if (event == RV_EVENT_SONG)
        album_artist_read();
}

/* Settings. */

static uint32_t chosen_mask(void)
{
    return playback_log_mask_from_setting(
        (uint32_t)rv_setting_int_get(self, KEY_COLUMNS));
}

static void load_order(void)
{
    if (rv_setting_read(self, KEY_ORDER, order, sizeof order) != sizeof order ||
        !playback_log_order_valid(order, sizeof order))
        playback_log_order_default(order);
}

/* Makes `reports[which]` the file `name` with its header, or none for NULL. A file
 * that stays the same takes rows again. */
static void report_set(unsigned which, const char *name, const char *header,
                       uint32_t header_bytes)
{
    struct report *old = reports[which];
    if (old && name && !strcmp(old->name, name)) {
        old->failed = old->logged = 0;
        return;
    }
    struct report *report = name ? rv_alloc(self, sizeof *report) : NULL;
    if (report) {
        report->header_bytes = header_bytes;
        memcpy(report->name, name, strlen(name));
        memcpy(report->header, header, header_bytes);
    }
    reports[which] = report;
    report_drop(old);
    if (name && !report)
        rv_log_error(self, "%s: no memory", name);
}

static void configure(void)
{
    char header[PLAYBACK_LOG_HEADER_MAX], name[1 + PLAYBACK_LOG_NAME_MAX] = "/";
    enabled = rv_setting_int_get(self, KEY_ENABLED) != 0;
    output.outputs = (uint8_t)(rv_setting_int_get(self, KEY_FORMAT) + 1);
    output.podcasts = (uint8_t)rv_setting_int_get(self, KEY_PODCASTS);
    output.audiobooks = (uint8_t)rv_setting_int_get(self, KEY_AUDIOBOOKS);
    output.csv = rv_setting_int_get(self, KEY_FILE_TYPE) == FILE_CSV;
    playback_log_layout_build(&output.layout, chosen_mask(), order);
    uint32_t bytes =
        playback_log_header(&output.layout, output.csv ? ',' : '\t', header);
    playback_log_file_name(&output.layout, header, bytes, output.csv, name + 1);
    unsigned outputs = enabled ? output.outputs : 0;
    report_set(SCROBBLER, outputs & PLAYBACK_LOG_SCROBBLER ? scrobbler_path : NULL,
               scrobbler_header, sizeof scrobbler_header - 1);
    report_set(DETAILED, outputs & PLAYBACK_LOG_DETAILED ? name : NULL, header, bytes);
}

static void store_int(uint16_t key, uint8_t type, int32_t value)
{
    rv_setting_write(self, key, type, &value, sizeof value);
}

/* The first load imports the playback-log.cfg of an earlier version and deletes it.
 * A stored Format marks the import as done. Format is written last, and a reset
 * stores the default, so no reboot imports a file the delete left behind. A file
 * that fails to open or read is tried again on the next load. A file over 1 KiB gives the
 * defaults and stays, as earlier versions ignored it. */
static void import_config(int first_load)
{
    uint32_t value;
    if (rv_setting_read(self, KEY_FORMAT, &value, sizeof value) == sizeof value)
        return;
    struct osos_path path;
    void *file;
    int found = 0, imported = 0;
    for (unsigned i = 0; first_load && !found && i < 2; i++) {
        osos_path_init(&path, config_paths[i]);
        int error = osos_file_open(&path, 1, &file);
        /* Only FileError_NotFound means the file is absent. */
        if (error && error != (int)FileError_NotFound)
            return;
        found = !error;
    }
    struct playback_log_config config;
    playback_log_config_parse(&config, NULL, 0);
    if (found) {
        char data[PLAYBACK_LOG_CONFIG_MAX + 1];
        uint32_t bytes = 0;
        int error = osos_file_read(file, data, sizeof data, &bytes);
        osos_file_close(file);
        /* An empty file reads as FileError_EndOfFile. */
        if (error && error != (int)FileError_EndOfFile)
            return;
        imported = bytes <= PLAYBACK_LOG_CONFIG_MAX;
        playback_log_config_parse(&config, data, bytes);
    }
    if (imported) {
        store_int(KEY_PODCASTS, RV_SETTING_TYPE_BOOL, config.podcasts);
        store_int(KEY_AUDIOBOOKS, RV_SETTING_TYPE_BOOL, config.audiobooks);
        uint32_t mask = 0;
        for (unsigned i = 0; i < config.column_count; i++)
            mask |= 1u << config.columns[i];
        if (config.column_count != PLAYBACK_LOG_COLUMN_COUNT)
            store_int(KEY_COLUMNS, RV_SETTING_TYPE_INT,
                      (int32_t)playback_log_setting_from_mask(mask));
        uint8_t listed[PLAYBACK_LOG_COLUMN_COUNT];
        playback_log_order_from_list(listed, config.columns, config.column_count);
        unsigned custom = 0;
        for (unsigned i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
            custom |= listed[i] != i;
        if (custom)
            rv_setting_write(self, KEY_ORDER, RV_SETTING_TYPE_BLOB, listed,
                             sizeof listed);
    }
    store_int(KEY_FORMAT, RV_SETTING_TYPE_INT, config.format - 1);
    /* The marker and the imported settings are on disk before the files go. */
    if (rv_setting_flush(self) == RV_DISK_ERROR)
        return;
    /* The /Reprise file wins over the old path's, which goes with it. */
    for (unsigned i = 0; imported && i < 2; i++) {
        osos_path_init(&path, config_paths[i]);
        osos_file_delete(&path);
    }
}

static int settings_ready, loading;

static void changed(uint16_t key)
{
    /* The writes of the import are read by this load. */
    if (loading)
        return;
    if (key == RV_SETTING_KEY_ALL) {
        loading = 1;
        import_config(!settings_ready);
        loading = 0;
        load_order();
    }
    /* A track that ended before the change goes by the settings of that time. */
    if (enabled)
        tracks_read();
    configure();
    if (key == RV_SETTING_KEY_ALL || key == KEY_ENABLED) {
        int result = rv_event_listen(
            self, RV_EVENT_BIT(RV_EVENT_TRACK_ENDED) | RV_EVENT_BIT(RV_EVENT_SONG),
            enabled);
        if (result != RV_OK)
            rv_log_error(self, "events: %d", result);
    }
    /* The player is constructed after the boot preferences. At boot the first
     * song event reads the Album Artist. */
    if (settings_ready && key == KEY_ENABLED && enabled)
        album_artist_read();
    settings_ready = 1;
    /* NULL also asks the panes' caption_text again. */
    if (key == KEY_FORMAT || key == KEY_FILE_TYPE || key == KEY_COLUMNS || key == KEY_ORDER)
        rv_ui_refresh(self, NULL);
}

static const rv_text_id format_labels[] = {
    RV_TEXT(format, scrobbler), RV_TEXT(format, detailed), RV_TEXT(format, both)};
static const rv_text_id format_captions[] = {
    RV_TEXT(format_caption, scrobbler),
    RV_TEXT(format_caption, detailed),
    RV_TEXT(format_caption, both),
};
static const rv_text_id file_type_labels[] = {RV_TEXT(file_type, tsv),
                                              RV_TEXT(file_type, csv)};
static const rv_text_id file_type_captions[] = {
    RV_TEXT(file_type_caption, tsv),
    RV_TEXT(file_type_caption, csv),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_ENABLED, RV_TEXT(enabled), 0),
    RV_SETTING_CHOICE(KEY_FORMAT, RV_TEXT(format, label), FORMAT_SCROBBLER,
                      format_labels, .captions = format_captions),
    RV_SETTING_CHOICE(KEY_FILE_TYPE, RV_TEXT(file_type, label), FILE_TSV,
                      file_type_labels, .captions = file_type_captions),
    RV_SETTING_MULTI(KEY_COLUMNS, RV_TEXT(columns), -1, playback_log_column_labels),
    RV_SETTING_BOOL(KEY_PODCASTS, RV_TEXT(podcasts), 0),
    RV_SETTING_BOOL(KEY_AUDIOBOOKS, RV_TEXT_STOCK(audiobooks), 0),
};

/* Column Order: the chosen columns in report order. Select picks a column up and a
 * second Select puts it on the highlighted row. */
static uint8_t picked = NO_ROW;
static struct playback_log_layout shown;

static uint32_t order_count(const struct rv_context *ctx)
{
    (void)ctx;
    playback_log_layout_build(&shown, chosen_mask(), order);
    return shown.count;
}

static const char *order_row(const struct rv_context *ctx, uint32_t index,
                             const char **detail)
{
    (void)ctx;
    *detail = index == picked ? rv_text(self, RV_TEXT(order, moving)) : NULL;
    uint8_t column = shown.columns[index];
    for (uint32_t i = 0; i < PLAYBACK_LOG_COLUMN_COUNT; i++)
        if (playback_log_column_at[i] == column)
            return rv_text(self, playback_log_column_labels[i]);
    return "";
}

static void move_column(uint32_t from, uint32_t to)
{
    picked = NO_ROW;
    playback_log_order_move(order, chosen_mask(), from, to);
    rv_setting_write(self, KEY_ORDER, RV_SETTING_TYPE_BLOB, order, sizeof order);
    rv_ui_refresh(self, "order");
    rv_ui_select(self, "order", to);
}

static int order_select(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (picked == NO_ROW) {
        picked = (uint8_t)index;
        rv_ui_refresh(self, "order");
    } else {
        move_column(picked, index);
    }
    return 0;
}

static void order_released(const struct rv_context *ctx)
{
    (void)ctx;
    picked = NO_ROW;
}

static int can_move_up(const struct rv_context *ctx)
{
    return ctx->row > 0;
}

static int can_move_down(const struct rv_context *ctx)
{
    return ctx->row >= 0 && (uint32_t)ctx->row + 1 < shown.count;
}

static void move_top(const struct rv_context *ctx)
{
    move_column((uint32_t)ctx->row, 0);
}

static void move_up(const struct rv_context *ctx)
{
    move_column((uint32_t)ctx->row, (uint32_t)ctx->row - 1);
}

static void move_down(const struct rv_context *ctx)
{
    move_column((uint32_t)ctx->row, (uint32_t)ctx->row + 1);
}

static void move_bottom(const struct rv_context *ctx)
{
    move_column((uint32_t)ctx->row, shown.count - 1);
}

static void reset_order(const struct rv_context *ctx)
{
    (void)ctx;
    picked = NO_ROW;
    playback_log_order_default(order);
    rv_setting_write(self, KEY_ORDER, RV_SETTING_TYPE_BLOB, order, sizeof order);
    rv_ui_refresh(self, "order");
}

static const struct rv_context_row order_menu[] = {
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_STOCK(move_to_top), move_top),
                   .available = can_move_up),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_STOCK(move_up), move_up),
                   .available = can_move_up),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_STOCK(move_down), move_down),
                   .available = can_move_down),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT_STOCK(move_to_bottom), move_bottom),
                   .available = can_move_down),
    RV_CONTEXT_ROW(RV_ROW_ACTION(RV_TEXT(order, reset), reset_order)),
};

enum {
    ROW_ENABLED,
    ROW_FORMAT,
    ROW_FILE_TYPE,
    ROW_COLUMNS,
    ROW_ORDER,
    ROW_PODCASTS,
    ROW_AUDIOBOOKS,
};

/* File Type, Columns and Column Order belong to the detailed report; ordering needs two
 * columns. */
static int row_available(const struct rv_context *ctx, uint32_t row)
{
    (void)ctx;
    int detailed = rv_setting_int_get(self, KEY_FORMAT) != FORMAT_SCROBBLER;
    if (row == ROW_FILE_TYPE || row == ROW_COLUMNS)
        return detailed;
    if (row == ROW_ORDER) {
        struct playback_log_layout layout;
        playback_log_layout_build(&layout, chosen_mask(), order);
        return detailed && layout.count > 1;
    }
    return 1;
}

static char columns_caption[24];

static const char *columns_text(const struct rv_context *ctx)
{
    (void)ctx;
    struct playback_log_layout layout;
    playback_log_layout_build(&layout, chosen_mask(), order);
    if (layout.count == PLAYBACK_LOG_COLUMN_COUNT)
        return rv_text(self, RV_TEXT(columns_caption, all));
    if (layout.count == 1)
        return rv_text(self, RV_TEXT(columns_caption, one));
    rv_format(columns_caption, sizeof columns_caption,
              rv_text(self, RV_TEXT(columns_caption, n)), (unsigned)layout.count);
    return columns_caption;
}

/* Standard when the chosen columns come in table order. */
static const char *order_text(const struct rv_context *ctx)
{
    (void)ctx;
    struct playback_log_layout layout;
    playback_log_layout_build(&layout, chosen_mask(), order);
    for (uint32_t i = 1; i < layout.count; i++)
        if (layout.columns[i] < layout.columns[i - 1])
            return rv_text(self, RV_TEXT(order, custom));
    return rv_text(self, RV_TEXT(order, standard));
}

static const struct rv_row rows[] = {
    [ROW_ENABLED] = RV_ROW_SETTING(RV_TEXT(enabled), KEY_ENABLED),
    [ROW_FORMAT] = RV_ROW_SETTING(RV_TEXT(format, label), KEY_FORMAT),
    [ROW_FILE_TYPE] = RV_ROW_SETTING(RV_TEXT(file_type, label), KEY_FILE_TYPE),
    [ROW_COLUMNS] = RV_ROW_SETTING(RV_TEXT(columns), KEY_COLUMNS),
    [ROW_ORDER] = RV_ROW_PUSH(RV_TEXT(column_order), "order"),
    [ROW_PODCASTS] = RV_ROW_SETTING(RV_TEXT(podcasts), KEY_PODCASTS),
    [ROW_AUDIOBOOKS] = RV_ROW_SETTING(RV_TEXT_STOCK(audiobooks), KEY_AUDIOBOOKS),
};
static const struct rv_pane panes[] = {
    [ROW_ENABLED] = {.caption_setting = KEY_ENABLED,
                     .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_FORMAT] = {.caption_setting = KEY_FORMAT,
                    .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_FILE_TYPE] = {.caption_setting = KEY_FILE_TYPE,
                       .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_COLUMNS] = {.caption_text = columns_text,
                     .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_ORDER] = {.caption_text = order_text,
                   .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_PODCASTS] = {.caption_setting = KEY_PODCASTS,
                      .bitmap = RV_BITMAP("settings-playback-log")},
    [ROW_AUDIOBOOKS] = {.caption_setting = KEY_AUDIOBOOKS,
                        .bitmap = RV_BITMAP("settings-playback-log")},
};

static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("log", RV_TEXT(playback_log), rows, panes,
                         .list.available = row_available),
    RV_SCREEN_DYNAMIC_LIST("order", RV_TEXT(column_order), order_count, order_row,
                           .dynamic.select = order_select, .layout = RV_LAYOUT_FULL,
                           RV_SCREEN_CONTEXT(order_menu), .released = order_released),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_SOUND_CHECK,
                  RV_ROW_PUSH(RV_TEXT(playback_log), "log"),
                  .pane = RV_PANE(.caption = RV_TEXT(save_your_listening_history),
                                  .bitmap = RV_BITMAP("settings-playback-log"))),
};

RV_DESCRIPTOR(extension, RV_SETTINGS(settings), .setting_changed = changed,
              .event = event, RV_SCREENS(screens), RV_ENTRIES(entries));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    playback_log_order_default(order);
    return &extension;
}
