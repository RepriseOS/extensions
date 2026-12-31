/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Adapted from RevisionOS Car Audio main.c by 0xAu
 * (aurelian-th/ipod-things e2ced6c): the media bridge between the iAP2
 * session and Apple's player and library.
 * Modified by the RepriseOS authors, 2026: RepriseOS SDK calls and symbol
 * names, cover art at its own size, the accessory task in place of the USB
 * task.
 */

#include "media.h"
#include "artwork.h"
#include "jpeg.h"
#include "osos-2.0.5.h"
#include "rates.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_system.h"

static rv_extension_handle self;

/* Slots: the UI task fills one and marks it READY, the accessory task takes
 * it (IN_USE) and the session hands it back through a done callback. */
enum { SLOT_IDLE, SLOT_READY, SLOT_IN_USE };

enum { PLAY_NONE, PLAY_ITEMS, PLAY_COLLECTION, PLAY_SPECIAL, PLAY_CURRENT };

enum {
    LIB_BATCH = 32,
    /* The most songs a play, a playlist's keys or the queue holds. Past
     * LIST_SHORT a list needs HEAP_FLOOR bytes left on the heap. */
    LIST_MAX = 16384,
    LIST_SHORT = 512,
    HEAP_FLOOR = 1024 * 1024,
    /* A long car message's block lives while the message is read. */
    RX_FLOOR = 128 * 1024,
    /* The longest walk over the library's records in one go. */
    RECORD_STEPS = 100000,
    /* Ticks of 50 ms that a play command reads as playing before the player
     * reports it. */
    PLAY_GRACE = 15,
    SEEK_STEP_MS = 10000,
    COVER_QUALITY = 85,
    COVER_MAX = 1024,
    /* The most a cover's JPEG takes; a larger one falls back to a smaller
     * thumbnail. */
    COVER_JPEG_MAX = 64 * 1024,
};

/* What the two tasks share while an accessory is connected, on the heap. */
struct media {
    /* Accessory task to UI task. */
    uint32_t actions;
    uint32_t seek_ms;
    uint8_t seek_valid;
    uint32_t jump_index, jump_ms;
    uint8_t jump_valid;
    uint8_t audio_wanted;
    uint32_t audio_rate;

    uint8_t play_kind;
    size_t play_count;
    uint32_t play_start;
    uint64_t play_collection;
    uint8_t play_collection_type;
    uint64_t play_start_item;
    /* The car's ids, in a block the UI task frees. */
    uint64_t *play_items;

    /* UI task to accessory task. */
    struct iap2_media_state shared_media;
    uint32_t shared_media_gen, fed_media_gen, polled_connection;

    uint8_t *art_buf;
    size_t art_cap;
    uint8_t art_state, art_cancel;
    uint64_t art_key;
    size_t art_len;

    uint8_t lib_active;
    uint32_t lib_gen;
    uint8_t lib_begin_state;
    uint32_t lib_begin_gen, lib_begin_total;
    char lib_begin_rev[IAP2_LIB_REVISION_MAX];
    /* Handed to the session with the begin slot; it gives them back through
     * on_playlists_done. */
    struct iap2_library_playlist *lib_begin_lists;
    size_t lib_begin_cap;
    size_t lib_begin_list_count;

    struct iap2_library_item *lib_batch;
    uint8_t lib_batch_state;
    uint32_t lib_batch_gen, lib_batch_id;
    size_t lib_batch_count;
    uint8_t lib_batch_eof;

    uint8_t pl_pending;
    uint32_t pl_gen;
    size_t pl_index;
    uint64_t pl_id;
    uint64_t *pl_keys;
    size_t pl_keys_cap;
    uint8_t pl_state;
    uint32_t pl_slot_gen;
    size_t pl_slot_index, pl_slot_count;

    uint64_t *q_keys;
    size_t q_keys_cap;
    uint8_t q_state;
    uint32_t q_slot_sig;
    size_t q_slot_count;

    /* media_feed's copy of shared_media, on the accessory task. */
    struct iap2_media_state fed_media;

    /* media_poll's track and the path of its file, on the UI task. */
    struct iap2_media_state polled;
    char path[258];
};

/* UI task only. The block above, for the length of a media_poll. */
static struct media *ui;
static uint8_t play_grace;
static void *last_art_record;
static uint32_t last_art_gen, last_art_connection;
static uint32_t ui_lib_gen;
static void *ui_lib_cursor;
static uint32_t ui_lib_next_batch;
static uint8_t ui_lib_done;
static uint32_t q_seen_sig, q_sent_sig, q_stable, last_q_connection;
static uint8_t last_q_start;
/* The records a play or a playlist's keys take, grown as they come. */
static void **matched;
static size_t matched_cap, matched_count;

static void copy_text(char *to, size_t capacity, const char *from)
{
    size_t i = 0;
    if (!to || !capacity)
        return;
    while (from && i + 1 < capacity && from[i]) {
        to[i] = from[i];
        i++;
    }
    to[i] = 0;
}

/* A block of up to `want` entries of `size` bytes: all of them, at most
 * LIST_MAX, while the heap keeps HEAP_FLOOR; else up to LIST_SHORT. *got is
 * the entry count, 0 without a block. */
static void *list_block(size_t want, size_t size, size_t *got)
{
    if (want > LIST_MAX)
        want = LIST_MAX;
    if (!want)
        want = 1;
    void *block = NULL;
    if (want > LIST_SHORT && rv_heap_free_bytes() >= want * size + HEAP_FLOOR)
        block = rv_alloc(self, (uint32_t)(want * size));
    if (!block) {
        if (want > LIST_SHORT)
            want = LIST_SHORT;
        block = rv_alloc(self, (uint32_t)(want * size));
    }
    *got = block ? want : 0;
    return block;
}

/* `record` at the end of `matched`; 0 once the list is full. */
static int add_match(void *record)
{
    if (matched_count == matched_cap) {
        size_t cap = 0;
        void **grown = matched_cap < LIST_MAX
                           ? list_block(matched_cap ? matched_cap * 2 : 64, sizeof *grown, &cap)
                           : NULL;
        if (!grown || cap <= matched_cap) {
            if (grown)
                rv_free(self, grown);
            return 0;
        }
        if (matched_count)
            memcpy(grown, matched, matched_count * sizeof *grown);
        if (matched)
            rv_free(self, matched);
        matched = grown;
        matched_cap = cap;
    }
    matched[matched_count++] = record;
    return 1;
}

/* A walk over a list's songs. It leaves out the first `skip`, and goes on to
 * the song at `want` once `matched` is full. */
struct walk {
    size_t skip, want;
    size_t seen; /* songs passed, the left out ones too */
    int cut;     /* `matched` filled up before the walk ended */
};

/* The walk's next song; 0 when the walk is over. */
static int take_match(struct walk *walk, void *record)
{
    if (walk->seen++ < walk->skip)
        return 1;
    if (!walk->cut && !add_match(record))
        walk->cut = 1;
    return !walk->cut || walk->seen <= walk->want;
}

static void drop_matches(void)
{
    if (matched)
        rv_free(self, matched);
    matched = NULL;
    matched_cap = matched_count = 0;
}

static uint64_t read_be64(const uint8_t *p)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; i++)
        v = v << 8 | p[i];
    return v;
}

static uint64_t read_u64(const void *base, size_t offset)
{
    const uint8_t *p = (const uint8_t *)base + offset;
    uint32_t lo = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    uint32_t hi = p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
    return (uint64_t)hi << 32 | lo;
}

/* The record's database id, the iAP2 media item id; the record's address
 * for a track without one. */
static uint64_t record_id(const void *record)
{
    if (!record)
        return 0;
    uint64_t id = read_u64(record, MediaRecord_dbid);
    return id ? id : (uint64_t)(uintptr_t)record;
}

static int valid_record(const void *record, const void *track_data)
{
    return record && track_data && RV_FIELD(record, MediaRecord_track_data, void *) == track_data;
}

/* The iAP2 media type of an audio record: music, podcast, audiobook or
 * iTunes U; -1 for video and records without a library entry. */
static int media_type(const void *record)
{
    if (!record || !RV_FIELD(record, MediaRecord_entries, void *))
        return -1;
    uint32_t kind = RV_FIELD(record, MediaRecord_media_kind, uint32_t);
    if (kind & (MediaKind_Movie | MediaKind_MusicVideo | MediaKind_TVShow | MediaKind_Rental))
        return -1;
    if (kind & MediaKind_Podcast)
        return IAP2_MEDIA_PODCAST;
    if (kind & MediaKind_Audiobook)
        return IAP2_MEDIA_AUDIOBOOK;
    if (kind & MediaKind_ITunesU)
        return IAP2_MEDIA_ITUNES_U;
    return kind == 0 || (kind & MediaKind_Music) ? IAP2_MEDIA_MUSIC : -1;
}

static int audio_record(const void *record)
{
    return media_type(record) >= 0;
}

static int music_record(const void *record)
{
    return media_type(record) == IAP2_MEDIA_MUSIC;
}

static uint32_t fnv1a(const char *text)
{
    uint32_t h = 2166136261u;
    if (!text)
        return 1;
    while (*text)
        h = (h ^ (uint8_t)*text++) * 16777619u;
    return h ? h : 1;
}

static uint32_t fnv1a_u64(uint32_t h, uint64_t v)
{
    for (unsigned i = 0; i < 8; i++, v >>= 8)
        h = (h ^ (uint8_t)v) * 16777619u;
    return h;
}

/* The library's track data and lists, from the main browser. */
static int library(void **track_data, struct MediaList ***lists, uint32_t *list_count)
{
    if (track_data)
        *track_data = NULL;
    if (lists)
        *lists = NULL;
    if (list_count)
        *list_count = 0;
    if (!App)
        return 0;
    void *browser = RV_FIELD(App, App_browser, void *);
    void *owner = browser ? MediaBrowser_GetOwner(browser) : NULL;
    if (!owner)
        return 0;
    void *td = RV_FIELD(owner, MediaBrowser_track_data, void *);
    if (!td || !TrackData_IsValid(td))
        return 0;
    struct MediaList **l = RV_FIELD(owner, MediaBrowser_library, struct MediaList **);
    uint32_t n = RV_FIELD(owner, MediaBrowser_library_count, uint32_t);
    if (!l || n > 4096)
        n = 0;
    if (track_data)
        *track_data = td;
    if (lists)
        *lists = l;
    if (list_count)
        *list_count = n;
    return 1;
}

static struct MediaList *find_list(struct MediaList **lists, uint32_t count, uint64_t id)
{
    for (uint32_t i = 0; lists && i < count; i++)
        if (lists[i] && read_u64(lists[i], MediaList_persistent_id) == id)
            return lists[i];
    return NULL;
}

/* ---- Session callbacks, accessory task ---- */

static uint32_t on_random(void *context)
{
    (void)context;
    return rv_clock_us() ^ 0x5a5a9696u;
}

static void on_usb_audio(void *context, bool active, uint32_t rate)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    m->audio_wanted = active;
    m->audio_rate = rate;
    rv_irq_restore(irq);
}

static void on_artwork_done(void *context, uint64_t key, bool completed)
{
    struct media *m = context;
    (void)key;
    (void)completed;
    uint32_t irq = rv_irq_save();
    if (m->art_state == SLOT_IN_USE) {
        m->art_state = SLOT_IDLE;
        m->art_cancel = 0;
    }
    rv_irq_restore(irq);
}

static void on_hid_action(void *context, iap2_remote_action_t action)
{
    struct media *m = context;
    if (action <= IAP2_REMOTE_NONE || (unsigned)action >= 32)
        return;
    uint32_t irq = rv_irq_save();
    m->actions |= 1u << action;
    rv_irq_restore(irq);
}

static void on_seek(void *context, uint32_t ms)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    m->seek_ms = ms;
    m->seek_valid = 1;
    rv_irq_restore(irq);
}

static void on_queue_jump(void *context, uint32_t index, uint32_t ms)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    m->jump_index = index;
    m->jump_ms = ms;
    m->jump_valid = 1;
    rv_irq_restore(irq);
}

/* A new library request, or its end: drops the slots of the last one. */
static void library_request(struct media *m, int active)
{
    uint32_t irq = rv_irq_save();
    m->lib_gen++;
    m->lib_active = active;
    if (m->lib_begin_state == SLOT_READY)
        m->lib_begin_state = SLOT_IDLE;
    if (m->lib_batch_state == SLOT_READY)
        m->lib_batch_state = SLOT_IDLE;
    m->pl_pending = 0;
    if (m->pl_state == SLOT_READY)
        m->pl_state = SLOT_IDLE;
    rv_irq_restore(irq);
}

static void on_library_start(void *context, uint32_t mask, const char *revision)
{
    struct media *m = context;
    (void)mask;
    (void)revision;
    library_request(m, 1);
}

static void on_library_stop(void *context)
{
    struct media *m = context;
    library_request(m, 0);
}

static void on_library_batch_done(void *context, uint32_t batch)
{
    struct media *m = context;
    (void)batch;
    uint32_t irq = rv_irq_save();
    if (m->lib_batch_state == SLOT_IN_USE)
        m->lib_batch_state = SLOT_IDLE;
    rv_irq_restore(irq);
}

static void on_playlist_keys_request(void *context, size_t index, uint64_t id)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    if (m->lib_active) {
        m->pl_gen = m->lib_gen;
        m->pl_index = index;
        m->pl_id = id;
        m->pl_pending = 1;
    }
    rv_irq_restore(irq);
}

static void on_playlist_keys_done(void *context, size_t index, bool completed)
{
    struct media *m = context;
    (void)index;
    (void)completed;
    uint32_t irq = rv_irq_save();
    if (m->pl_state == SLOT_IN_USE)
        m->pl_state = SLOT_IDLE;
    rv_irq_restore(irq);
}

static void on_queue_keys_done(void *context, bool completed)
{
    struct media *m = context;
    (void)completed;
    uint32_t irq = rv_irq_save();
    if (m->q_state == SLOT_IN_USE)
        m->q_state = SLOT_IDLE;
    rv_irq_restore(irq);
}

static void on_play_current(void *context)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    m->play_kind = PLAY_CURRENT;
    rv_irq_restore(irq);
}

static void on_play_items(void *context, const uint8_t *ids, size_t count, uint32_t start)
{
    struct media *m = context;
    if (!ids || !count)
        return;
    size_t cap = 0;
    uint64_t *items = list_block(count, sizeof *items, &cap);
    if (!items)
        return;
    /* A shorter block keeps the start track, from half a block before it. */
    size_t first = 0;
    int cut = count > cap;
    if (cut) {
        if (start < count && start >= cap)
            first = start - cap / 2;
        count = count - first < cap ? count - first : cap;
    }
    for (size_t i = 0; i < count; i++)
        items[i] = read_be64(ids + (first + i) * 8);
    uint32_t irq = rv_irq_save();
    uint64_t *old = m->play_items;
    m->play_items = items;
    m->play_count = count;
    m->play_start = start - (uint32_t)first;
    m->play_kind = PLAY_ITEMS;
    rv_irq_restore(irq);
    if (old)
        rv_free(self, old);
}

static void on_play_collection(void *context, uint64_t id, uint8_t type, uint32_t start)
{
    struct media *m = context;
    uint32_t irq = rv_irq_save();
    m->play_collection = id;
    m->play_collection_type = type;
    m->play_start = start;
    m->play_kind = PLAY_COLLECTION;
    rv_irq_restore(irq);
}

static void on_play_special(void *context, uint8_t type, uint64_t start_item)
{
    struct media *m = context;
    (void)type;
    uint32_t irq = rv_irq_save();
    m->play_start_item = start_item;
    m->play_kind = PLAY_SPECIAL;
    rv_irq_restore(irq);
}

/* Blocks for long car messages, while the heap keeps RX_FLOOR. */
static void *on_alloc(void *context, size_t bytes)
{
    (void)context;
    if (rv_heap_free_bytes() < bytes + RX_FLOOR)
        return NULL;
    return rv_alloc(self, (uint32_t)bytes);
}

static void on_free(void *context, void *block)
{
    (void)context;
    rv_free(self, block);
}

static void on_playlists_done(void *context, const struct iap2_library_playlist *lists)
{
    (void)context;
    rv_free(self, (void *)lists);
}

static const struct iap2_session_ops ops = {
    .alloc = on_alloc,
    .free = on_free,
    .on_playlists_done = on_playlists_done,
    .random32 = on_random,
    .on_usb_audio = on_usb_audio,
    .on_hid_action = on_hid_action,
    .on_seek_ms = on_seek,
    .on_queue_jump = on_queue_jump,
    .on_artwork_done = on_artwork_done,
    .on_library_start = on_library_start,
    .on_library_stop = on_library_stop,
    .on_library_batch_done = on_library_batch_done,
    .on_playlist_keys_request = on_playlist_keys_request,
    .on_playlist_keys_done = on_playlist_keys_done,
    .on_queue_keys_done = on_queue_keys_done,
    .on_play_library_current = on_play_current,
    .on_play_library_items = on_play_items,
    .on_play_library_collection = on_play_collection,
    .on_play_library_special = on_play_special,
};

struct media *media_open(rv_extension_handle handle, struct iap2_session_ops *out)
{
    self = handle;
    struct media *m = rv_alloc(self, sizeof *m);
    *out = ops;
    out->context = m;
    return m;
}

/* ---- Accessory task: results into the session ---- */

static void release(uint8_t *state)
{
    uint32_t irq = rv_irq_save();
    if (*state == SLOT_IN_USE)
        *state = SLOT_IDLE;
    rv_irq_restore(irq);
}

void media_feed(struct media *m, struct iap2_session *s, uint32_t connection)
{
    int set_media = 0, clear_art = 0, set_art = 0, begin = 0, batch = 0, keys = 0, queue = 0;
    uint64_t a_key = 0;
    const uint8_t *a_data = NULL;
    size_t a_len = 0;
    uint32_t b_total = 0, b_id = 0, q_sig = 0;
    char b_rev[IAP2_LIB_REVISION_MAX];
    size_t b_lists = 0, b_count = 0, k_index = 0, k_count = 0, q_count = 0;
    const struct iap2_library_item *b_items = NULL;
    const struct iap2_library_playlist *b_lists_ptr = NULL;
    const uint64_t *k_ptr = NULL, *q_ptr = NULL;
    bool b_eof = false;

    uint32_t irq = rv_irq_save();
    if (m->shared_media_gen != m->fed_media_gen && m->polled_connection == connection) {
        m->fed_media = m->shared_media;
        m->fed_media_gen = m->shared_media_gen;
        set_media = 1;
    }
    if (m->art_cancel) {
        m->art_cancel = 0;
        clear_art = 1;
        if (m->art_state == SLOT_READY)
            m->art_state = SLOT_IDLE;
    } else if (m->art_state == SLOT_READY && m->art_buf && m->art_len) {
        m->art_state = SLOT_IN_USE;
        a_key = m->art_key;
        a_data = m->art_buf;
        a_len = m->art_len;
        set_art = 1;
    }
    if (m->lib_begin_state == SLOT_READY) {
        if (m->lib_active && m->lib_begin_gen == m->lib_gen) {
            m->lib_begin_state = SLOT_IN_USE;
            b_total = m->lib_begin_total;
            copy_text(b_rev, sizeof b_rev, m->lib_begin_rev);
            b_lists = m->lib_begin_list_count;
            b_lists_ptr = m->lib_begin_lists;
            m->lib_begin_lists = NULL;
            m->lib_begin_cap = 0;
            begin = 1;
        } else {
            m->lib_begin_state = SLOT_IDLE;
        }
    }
    if (m->lib_batch_state == SLOT_READY) {
        if (m->lib_active && m->lib_batch_gen == m->lib_gen) {
            b_id = m->lib_batch_id;
            b_count = m->lib_batch ? m->lib_batch_count : 0;
            b_eof = m->lib_batch_eof;
            b_items = b_count ? m->lib_batch : NULL;
            m->lib_batch_state = b_items ? SLOT_IN_USE : SLOT_IDLE;
            batch = 1;
        } else {
            m->lib_batch_state = SLOT_IDLE;
        }
    }
    if (m->pl_state == SLOT_READY) {
        if (m->lib_active && m->pl_slot_gen == m->lib_gen) {
            k_index = m->pl_slot_index;
            k_count = m->pl_keys ? m->pl_slot_count : 0;
            k_ptr = k_count ? m->pl_keys : NULL;
            m->pl_state = k_ptr ? SLOT_IN_USE : SLOT_IDLE;
            keys = 1;
        } else {
            m->pl_state = SLOT_IDLE;
        }
    }
    if (m->q_state == SLOT_READY) {
        q_sig = m->q_slot_sig;
        q_count = m->q_keys ? m->q_slot_count : 0;
        q_ptr = q_count ? m->q_keys : NULL;
        m->q_state = q_ptr ? SLOT_IN_USE : SLOT_IDLE;
        queue = 1;
    }
    rv_irq_restore(irq);

    if (set_media)
        iap2_session_set_media(s, &m->fed_media);

    /* Before the first track the car hears the rate it set. */
    uint32_t host = RV_FIELD(USBAudioState, USBAudioState_host_rate, uint32_t);
    if (host >= 8000 && host <= 48000 && !s->media.has_track && s->media.sample_rate != host) {
        if (s->media_synced) {
            struct iap2_media_state media = s->media;
            media.sample_rate = host;
            iap2_session_set_media(s, &media);
        } else {
            s->media.sample_rate = host;
        }
    }

    if (clear_art) {
        iap2_session_clear_artwork(s);
        release(&m->art_state);
    } else if (set_art) {
        iap2_session_set_artwork(s, a_key, a_data, a_len);
    }
    if (begin) {
        iap2_session_library_set_playlists(s, b_lists_ptr, b_lists);
        iap2_session_library_begin(s, b_total, b_rev);
        release(&m->lib_begin_state);
    }
    if (batch && !iap2_session_library_supply_batch(s, b_id, b_items, b_count, b_eof) && b_items)
        release(&m->lib_batch_state);
    if (keys && !iap2_session_library_supply_playlist_keys(s, k_index, k_ptr, k_count) && k_ptr)
        release(&m->pl_state);
    if (queue && !iap2_session_set_queue(s, q_sig, q_ptr, q_count) && q_ptr)
        release(&m->q_state);
}

void media_disconnect(struct media *m)
{
    uint32_t irq = rv_irq_save();
    m->audio_wanted = 0;
    m->actions = 0;
    m->seek_valid = 0;
    m->jump_valid = 0;
    m->play_kind = PLAY_NONE;
    uint64_t *items = m->play_items;
    m->play_items = NULL;
    if (m->art_state == SLOT_READY) {
        m->art_state = SLOT_IDLE;
        m->art_cancel = 0;
    }
    m->lib_gen++;
    m->lib_active = 0;
    if (m->lib_begin_state == SLOT_READY)
        m->lib_begin_state = SLOT_IDLE;
    if (m->lib_batch_state == SLOT_READY)
        m->lib_batch_state = SLOT_IDLE;
    m->pl_pending = 0;
    if (m->pl_state == SLOT_READY)
        m->pl_state = SLOT_IDLE;
    if (m->q_state == SLOT_READY)
        m->q_state = SLOT_IDLE;
    rv_irq_restore(irq);
    if (items)
        rv_free(self, items);
}

int media_audio_wanted(struct media *m, uint32_t *rate)
{
    uint32_t irq = rv_irq_save();
    int wanted = m->audio_wanted;
    *rate = m->audio_rate;
    rv_irq_restore(irq);
    return wanted;
}

/* ---- UI task: Apple's player and library ---- */

static int player_has_track(void)
{
    void *player = rv_player_lock();
    int has = RV_FIELD(player, MediaPlayer_current_track, void *) != NULL;
    rv_player_unlock(player);
    return has;
}

static void resume(void)
{
    if (!GameAudio_IsPlaying()) {
        GameAudio_TogglePlayPause(0);
        play_grace = PLAY_GRACE;
    }
}

static void dispatch_remote(uint32_t mask, int has_seek, uint32_t ms)
{
    /* Play with nothing loaded plays all songs, as after a restart. */
    if ((mask & (1u << IAP2_REMOTE_PLAY_PAUSE | 1u << IAP2_REMOTE_PLAY)) && !player_has_track()) {
        uint32_t irq = rv_irq_save();
        if (ui->play_kind == PLAY_NONE) {
            ui->play_kind = PLAY_SPECIAL;
            ui->play_start_item = 0;
        }
        rv_irq_restore(irq);
        mask &= ~(1u << IAP2_REMOTE_PLAY_PAUSE | 1u << IAP2_REMOTE_PLAY);
    }
    if (mask & 1u << IAP2_REMOTE_PLAY_PAUSE)
        GameAudio_TogglePlayPause(0);
    if ((mask & 1u << IAP2_REMOTE_PLAY) && !GameAudio_IsPlaying())
        GameAudio_TogglePlayPause(0);
    if ((mask & 1u << IAP2_REMOTE_PAUSE) && GameAudio_IsPlaying())
        GameAudio_TogglePlayPause(0);
    if (mask & 1u << IAP2_REMOTE_STOP)
        GameAudio_Stop();
    if (mask & 1u << IAP2_REMOTE_NEXT)
        GameAudio_NextTrack();
    if (mask & 1u << IAP2_REMOTE_PREV)
        GameAudio_PreviousTrack();
    if (mask & 1u << IAP2_REMOTE_FFWD)
        GameAudio_Seek(GameAudio_GetPosition() + SEEK_STEP_MS);
    if (mask & 1u << IAP2_REMOTE_REW) {
        uint32_t pos = GameAudio_GetPosition();
        GameAudio_Seek(pos > SEEK_STEP_MS ? pos - SEEK_STEP_MS : 0);
    }
    if (mask & 1u << IAP2_REMOTE_SHUFFLE_TOGGLE)
        GameAudio_SetPlaybackOrder(GameAudio_IsShuffleEnabled() ? 0 : 1);
    if (mask & 1u << IAP2_REMOTE_REPEAT_NEXT)
        GameAudio_SetRepeatMode(GameAudio_IsRepeatOne()   ? GameRepeatMode_All
                                : GameAudio_IsRepeatAll() ? GameRepeatMode_Off
                                                          : GameRepeatMode_One);
    if (has_seek)
        GameAudio_Seek(ms);
}

/* The entry of the playing list at place `index` of the queue the car shows.
 * step_queue leaves out the entries without a song. -1 past the end. */
static int queue_place(void *view, const void *track_data, uint32_t count, uint32_t index)
{
    for (uint32_t i = 0; i < count; i++) {
        struct MediaEntry *e = PlaybackList_GetEntryByIndex(view, i);
        if (e && valid_record(RV_FIELD(e, MediaEntry_song_record, void *), track_data) &&
            !index--)
            return (int)i;
    }
    return -1;
}

/* Plays place `index` of the queue the car shows, from `ms`. */
static void dispatch_jump(uint32_t index, uint32_t ms)
{
    void *td;
    if (!library(&td, NULL, NULL))
        return;
    void *player = rv_player_lock();
    void *view = (uint8_t *)player + MediaPlayer_playback_view;
    struct MediaList *list =
        MediaListView_IsValid(view) ? RV_FIELD(view, MediaListView_list, struct MediaList *) : NULL;
    struct MediaEntry *root = list ? RV_FIELD(list, MediaList_root, struct MediaEntry *) : NULL;
    uint32_t count = root ? RV_FIELD(root, MediaEntry_groups, uint32_t) : 0;
    int place = queue_place(view, td, count, index);
    int found = place >= 0;
    if (found) {
        ArtworkSession_Stop((uint8_t *)player + MediaPlayer_artwork_session);
        MediaPlayer_PlayIndex(player, place, 0, ms, 0);
        play_grace = PLAY_GRACE;
    }
    rv_player_unlock(player);
    rv_log_debug(self, "Queue pick %lu of %lu%s", (unsigned long)index, (unsigned long)count,
                 found ? "" : ", not in the queue");
    if (found) {
        App_SyncCurrentItem(App);
        if (NowPlayingModel_Instance)
            NowPlayingModel_RefreshCurrentItem(NowPlayingModel_Instance);
    }
}

static int item_text(const struct MediaItem *item, uint32_t slot, char *to, size_t capacity)
{
    uint32_t string[NativeString_bytes / 4];
    struct NativeString *ns = (struct NativeString *)string;
    if (capacity)
        to[0] = 0;
    const char *text = rv_item_text(item, slot, ns);
    if (text)
        rv_copy_utf8(to, capacity, text);
    NativeString_Destroy(ns);
    return text != NULL;
}

static int collection_matches(void *record, uint8_t type, uint32_t hash)
{
    static const uint32_t slots[] = {0, MediaItem_artist_method, MediaItem_album_method,
                                     MediaItem_display_artist_method, MediaItem_genre_method,
                                     MediaItem_composer_method};
    /* The car hashed the names as the library items carry them, cut to
     * their fields' sizes. */
    static const uint8_t sizes[] = {0, sizeof ui->lib_batch->artist, sizeof ui->lib_batch->album,
                                    sizeof ui->lib_batch->album_artist, sizeof ui->lib_batch->genre,
                                    sizeof ui->lib_batch->composer};
    if (type < 1 || type > 5)
        return 0;
    uint32_t raw[MediaItem_bytes / 4];
    struct MediaItem *item = (struct MediaItem *)raw;
    char text[sizeof ui->lib_batch->artist];
    int match = 0;
    MediaItem_InitFromRecord(item, record, 0);
    if (rv_item_valid(item)) {
        int has = item_text(item, slots[type], text, sizes[type]);
        if (!has && type == 1)
            has = item_text(item, MediaItem_display_artist_method, text, sizes[type]);
        match = has && fnv1a(text) == hash;
    }
    MediaItem_Destroy(item);
    return match;
}

/* The record that plays has database id `id`. */
static int playing_id(void *track_data, uint64_t id)
{
    uint32_t raw[MediaItem_bytes / 4];
    struct MediaItem *item = (struct MediaItem *)raw;
    void *player = rv_player_lock();
    rv_player_current(player, item);
    void *record = rv_item_valid(item) ? RV_FIELD(item, MediaItem_record, void *) : NULL;
    int same = valid_record(record, track_data) && record_id(record) == id;
    MediaItem_Destroy(item);
    rv_player_unlock(player);
    return same;
}

/* Replaces the playing list with `count` records and plays record `at`.
 * step_queue sends the car the new list. */
static uint32_t play_records(void *track_data, size_t count, uint32_t at)
{
    int shuffle = GameAudio_IsShuffleEnabled();
    uint32_t added = 0, play_at = 0;
    int placed = 0;
    void *player = rv_player_lock();
    ArtworkSession_Stop((uint8_t *)player + MediaPlayer_artwork_session);
    MediaPlayer_InitializePlaybackList(player, 0, 3);
    void *view = (uint8_t *)player + MediaPlayer_playback_view;
    struct MediaList *list = RV_FIELD(view, MediaListView_list, struct MediaList *);
    struct MediaEntry *root = list ? RV_FIELD(list, MediaList_root, struct MediaEntry *) : NULL;
    if (MediaListView_IsValid(view) && root) {
        struct MediaEntry *tail = NULL;
        TrackData_AcquireStringCaches(track_data);
        for (size_t i = 0; i < count; i++) {
            void *record = matched[i];
            if (!valid_record(record, track_data))
                continue;
            struct MediaEntry *source = RV_FIELD(record, MediaRecord_entries, struct MediaEntry *);
            if (!source || (RV_FIELD(source, MediaEntry_flags, uint32_t) & MediaEntryFlags_Group))
                continue;
            struct MediaEntry *cursor[2] = {root, tail};
            struct MediaEntry *entry = MediaList_CopyEntryAtPosition(source, list, cursor, 0);
            if (entry) {
                /* The start track, or the next one that went in. */
                if (i >= at && !placed) {
                    play_at = added;
                    placed = 1;
                }
                tail = entry;
                added++;
            }
        }
        TrackData_ReleaseStringCaches(track_data);
        if (added) {
            MediaList_NotifyChanged(list);
            MediaPlayer_ClearPreparedTrack(player);
            Audio_SetPlaybackSource(RV_FIELD(player, MediaPlayer_playback_source, void *));
            MediaPlayer_PlayIndex(player, (int)(play_at < added ? play_at : 0), 0, 0, 0);
            q_seen_sig = q_sent_sig = 0;
            play_grace = PLAY_GRACE;
        }
    }
    rv_player_unlock(player);
    if (added && shuffle && !GameAudio_IsShuffleEnabled())
        GameAudio_SetPlaybackOrder(1);
    if (added) {
        App_SyncCurrentItem(App);
        if (NowPlayingModel_Instance)
            NowPlayingModel_RefreshCurrentItem(NowPlayingModel_Instance);
    }
    return added;
}

/* A car id with its place in the car's request. */
struct wanted {
    uint64_t id;
    uint32_t at;
};

/* Ordered by id, then by place. */
static int wanted_after(const struct wanted *a, const struct wanted *b)
{
    return a->id > b->id || (a->id == b->id && a->at > b->at);
}

static void sift_wanted(struct wanted *w, size_t root, size_t count)
{
    for (size_t child; (child = 2 * root + 1) < count; root = child) {
        if (child + 1 < count && wanted_after(&w[child + 1], &w[child]))
            child++;
        if (!wanted_after(&w[child], &w[root]))
            return;
        struct wanted t = w[root];
        w[root] = w[child];
        w[child] = t;
    }
}

/* Heap sort: a list holds thousands. */
static void heap_sort(struct wanted *w, size_t count)
{
    for (size_t i = count / 2; i-- > 0;)
        sift_wanted(w, i, count);
    for (size_t end = count; end-- > 1;) {
        struct wanted t = w[0];
        w[0] = w[end];
        w[end] = t;
        sift_wanted(w, 0, end);
    }
}

/* The car's ids sorted; an id it repeats finds its first place. */
static void sort_wanted(struct wanted *w, const uint64_t *ids, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        w[i].id = ids[i];
        w[i].at = (uint32_t)i;
    }
    heap_sort(w, count);
}

/* The request place of `id`, or -1. */
static long find_wanted(const struct wanted *w, size_t count, uint64_t id)
{
    size_t low = 0, high = count;
    while (low < high) {
        size_t mid = (low + high) / 2;
        if (w[mid].id < id)
            low = mid + 1;
        else
            high = mid;
    }
    return low < count && w[low].id == id ? (long)w[low].at : -1;
}

/* The records of a list's songs into `matched`. */
static void list_records(struct MediaList *list, void *track_data, struct walk *walk)
{
    struct MediaEntry *root = list ? RV_FIELD(list, MediaList_root, struct MediaEntry *) : NULL;
    struct MediaEntry *e = root ? RV_FIELD(root, MediaEntry_group_first, struct MediaEntry *) : NULL;
    for (uint32_t steps = 0; e && steps < RECORD_STEPS; steps++) {
        if (!(RV_FIELD(e, MediaEntry_flags, uint32_t) & MediaEntryFlags_Group)) {
            void *record = RV_FIELD(e, MediaEntry_song_record, void *);
            if (valid_record(record, track_data) && audio_record(record) &&
                !take_match(walk, record))
                break;
        }
        e = RV_FIELD(e, MediaEntry_next, struct MediaEntry *);
    }
}

/* The records of a collection's songs into `matched`: a playlist for type 0,
 * else the songs whose artist, album, genre or composer has the id's hash. */
static void collection_records(struct MediaList *playlist, void *track_data, uint8_t type,
                               uint32_t hash, struct walk *walk)
{
    if (type == 0) {
        list_records(playlist, track_data, walk);
        return;
    }
    void *record = RV_FIELD(track_data, TrackData_records, void *);
    TrackData_AcquireStringCaches(track_data);
    for (uint32_t steps = 0; steps < RECORD_STEPS && valid_record(record, track_data); steps++) {
        if (audio_record(record) && collection_matches(record, type, hash) &&
            !take_match(walk, record))
            break;
        record = RV_FIELD(record, MediaRecord_next, void *);
    }
    TrackData_ReleaseStringCaches(track_data);
}

static uint32_t disc_and_track(const void *record)
{
    return (uint32_t)RV_FIELD(record, MediaRecord_disc_number, uint16_t) << 16 |
           RV_FIELD(record, MediaRecord_track_number, uint16_t);
}

/* Sorts the first n matches, keeping the library's order for equal ones.
 * Returns 0 without the memory a long list needs. */
static int sort_by_disc_and_track(size_t n)
{
    size_t got = 0;
    struct wanted *w = n > 1 ? list_block(n, sizeof *w, &got) : NULL;
    if (w && got == n) {
        for (size_t i = 0; i < n; i++) {
            w[i].id = (uint64_t)disc_and_track(matched[i]) << 32 | i;
            w[i].at = (uint32_t)i;
        }
        heap_sort(w, n);
        /* Place k takes the match from w[k].at, one cycle at a time. */
        for (size_t k = 0; k < n; k++) {
            if (w[k].at == UINT32_MAX)
                continue;
            void *first = matched[k];
            size_t j = k;
            for (;;) {
                size_t from = w[j].at;
                w[j].at = UINT32_MAX;
                if (from == k) {
                    matched[j] = first;
                    break;
                }
                matched[j] = matched[from];
                j = from;
            }
        }
        rv_free(self, w);
        return 1;
    }
    if (w)
        rv_free(self, w);
    if (n > LIST_SHORT)
        return 0;
    for (size_t i = 1; i < n; i++) {
        void *record = matched[i];
        uint32_t key = disc_and_track(record);
        size_t k = i;
        for (; k > 0 && disc_and_track(matched[k - 1]) > key; k--)
            matched[k] = matched[k - 1];
        matched[k] = record;
    }
    return 1;
}

static void play_list(uint8_t kind, const uint64_t *items, size_t count, uint32_t start,
                      uint64_t collection, uint8_t type, uint64_t start_item);

static void dispatch_play(void)
{
    uint32_t irq = rv_irq_save();
    uint8_t kind = ui->play_kind;
    size_t count = ui->play_count;
    uint32_t start = ui->play_start;
    uint64_t collection = ui->play_collection;
    uint8_t type = ui->play_collection_type;
    uint64_t start_item = ui->play_start_item;
    uint64_t *items = ui->play_items;
    ui->play_items = NULL;
    ui->play_kind = PLAY_NONE;
    rv_irq_restore(irq);
    if (kind != PLAY_ITEMS && items) {
        rv_free(self, items);
        items = NULL;
    }
    if (kind == PLAY_NONE)
        return;
    if (kind == PLAY_ITEMS && !items)
        return;
    play_list(kind, items, count, start, collection, type, start_item);
    if (items)
        rv_free(self, items);
}

static void play_list(uint8_t kind, const uint64_t *items, size_t count, uint32_t start,
                      uint64_t collection, uint8_t type, uint64_t start_item)
{
    /* Play on the current queue: the car's Play, and its "play the library"
     * without a start track while a track is loaded. With nothing loaded
     * both play all songs. */
    if (kind == PLAY_CURRENT || (kind == PLAY_SPECIAL && !start_item)) {
        if (player_has_track()) {
            resume();
            return;
        }
        kind = PLAY_SPECIAL;
        start_item = 0;
    }

    void *td;
    struct MediaList **lists;
    uint32_t list_count;
    if (!library(&td, &lists, &list_count)) {
        if (kind == PLAY_SPECIAL)
            resume();
        return;
    }
    if (kind == PLAY_ITEMS && count == 1 && GameAudio_IsPlaying() && playing_id(td, items[0])) {
        /* The song plays on in the iPod's list, which goes to the car. */
        q_sent_sig = 0;
        return;
    }

    size_t n = 0;
    uint32_t at = start;
    drop_matches();
    if (kind == PLAY_ITEMS) {
        /* `matched` holds the records at the request's places. */
        size_t want = 0, found = 0, sorted = 0;
        struct wanted *w = list_block(count, sizeof *w, &sorted);
        matched = sorted ? list_block(sorted, sizeof *matched, &want) : NULL;
        matched_cap = want;
        if (want > count)
            want = count;
        /* A shorter list keeps the start track, from half a list before it. */
        size_t first = 0;
        if (start >= want && start < count) {
            first = start - want / 2;
            if (first + want > count)
                first = count - want;
        }
        start -= (uint32_t)first;
        if (w)
            sort_wanted(w, items + first, want);
        void *record = RV_FIELD(td, TrackData_records, void *);
        for (uint32_t steps = 0; found < want && steps < RECORD_STEPS && valid_record(record, td);
             steps++) {
            long k = audio_record(record) ? find_wanted(w, want, record_id(record)) : -1;
            if (k >= 0 && !matched[k]) {
                matched[k] = record;
                found++;
            }
            record = RV_FIELD(record, MediaRecord_next, void *);
        }
        if (w)
            rv_free(self, w);
        uint32_t target = 0;
        for (size_t k = 0; k < want; k++) {
            if (!matched[k])
                continue;
            if (k == start)
                target = (uint32_t)n;
            matched[n++] = matched[k];
        }
        matched_count = n;
        at = target;
    } else if (kind == PLAY_COLLECTION && type <= 5) {
        struct MediaList *playlist = type ? NULL : find_list(lists, list_count, collection);
        uint32_t hash = (uint32_t)collection;
        /* The car lists an album by disc and track, and counts the start
         * index in that order. */
        int album = type == 2;
        struct walk walk = {.want = album ? 0 : start};
        collection_records(playlist, td, type, hash, &walk);
        if (album) {
            /* A part of an album does not tell where the start track is. */
            if (!sort_by_disc_and_track(matched_count) || walk.cut)
                at = 0;
        } else if (start >= matched_count && start < walk.seen) {
            /* A shorter list keeps the start track, from half a list before
             * it. */
            walk = (struct walk){.skip = start - matched_count / 2, .want = start};
            at = start - (uint32_t)walk.skip;
            matched_count = 0;
            collection_records(playlist, td, type, hash, &walk);
        }
        n = matched_count;
    } else if (kind == PLAY_SPECIAL) {
        /* All songs, from the start item when the list ends before it. */
        at = 0;
        void *record = RV_FIELD(td, TrackData_records, void *), *from = NULL;
        size_t position = 0;
        int full = 0;
        for (uint32_t steps = 0; steps < RECORD_STEPS && valid_record(record, td); steps++) {
            if (music_record(record)) {
                if (start_item && !from && record_id(record) == start_item) {
                    from = record;
                    at = (uint32_t)position;
                }
                if (!full && !add_match(record))
                    full = 1;
                if (full && (from || !start_item))
                    break;
                position++;
            }
            record = RV_FIELD(record, MediaRecord_next, void *);
        }
        if (from && at >= matched_count) {
            at = 0;
            matched_count = 0;
            record = from;
            for (uint32_t steps = 0; steps < RECORD_STEPS && valid_record(record, td); steps++) {
                if (music_record(record) && !add_match(record))
                    break;
                record = RV_FIELD(record, MediaRecord_next, void *);
            }
        }
        n = matched_count;
    }
    if (at >= n)
        at = 0;
    if (n)
        play_records(td, n, at);
    else if (kind == PLAY_SPECIAL)
        resume();
    drop_matches();
}

/* A positive IEEE single in Hz as the UAC1 rate: 88.2 and 176.4 kHz play at
 * 44.1, 96 and 192 kHz at 48. */
static uint32_t record_rate(uint32_t bits)
{
    uint32_t exp = bits >> 23 & 0xff;
    if ((bits & 0x80000000u) || exp < 127 || exp > 150)
        return 0;
    uint32_t hz = ((bits & 0x7fffff) | 0x800000) >> (150 - exp);
    if (hz == 88200 || hz == 176400)
        return 44100;
    if (hz == 96000 || hz == 192000)
        return 48000;
    return hz >= 8000 && hz <= 48000 ? hz : 0;
}

/* The playback rate rv_accessory_status reports while digital audio is on;
 * 0 while it is off. */
static uint32_t playing_rate;
static uint8_t playing_rates;

/* The rate the car hears for a track at `track` Hz (0 when unknown). While
 * digital audio is on it is the rate of the playback. Before, it is the rate
 * Apple's player picks: 32, 44.1 or 48 kHz, with 8 and 16 kHz at 32 kHz,
 * 11.025 and 22.05 kHz at 44.1 kHz, 12 and 24 kHz at 48 kHz. pick_rate in
 * main.c keeps it to the rates the car has. */
static uint32_t playback_rate(uint32_t track, uint32_t fallback)
{
    if (playing_rate >= 8000 && playing_rate <= 48000)
        return playing_rate;
    if (!track)
        return fallback;
    uint32_t rate = track <= 32000 ? 32000 : track <= 44100 ? 44100 : 48000;
    if (track == 11025 || track == 22050)
        rate = 44100;
    if (track == 12000 || track == 24000)
        rate = 48000;
    return rates_pick(playing_rates, rate);
}

/* Power_GetChargeState, as Battery Percentage reads it. */
enum { CHARGE_CHARGING = 1, CHARGE_FULL = 3 };

static void poll_media(struct iap2_media_state *out, char *path, size_t path_capacity,
                       void **record_out, uint32_t *gen_out, int want_path)
{
    memset(out, 0, sizeof *out);
    copy_text(out->device_name, sizeof out->device_name, "iPod");
    /* 0 to 22; negative before the gauge's first reading. */
    int level = GameSystem_GetBatteryLevel();
    if (level < 0 || level > GameSystem_BatteryLevelMax)
        level = GameSystem_BatteryLevelMax;
    out->battery_pct = (uint8_t)(level * 100 / GameSystem_BatteryLevelMax);
    uint32_t charge = Power_GetChargeState();
    out->charging = charge == CHARGE_CHARGING;
    out->charged = charge == CHARGE_FULL;
    path[0] = 0;
    *record_out = NULL;
    *gen_out = 0;
    uint32_t host = RV_FIELD(USBAudioState, USBAudioState_host_rate, uint32_t);
    out->sample_rate = host >= 8000 && host <= 48000 ? host : 44100;

    out->play_state = GameAudio_IsPlaying()  ? IAP2_PLAY_PLAYING
                      : GameAudio_IsPaused() ? IAP2_PLAY_PAUSED
                                             : IAP2_PLAY_STOPPED;
    out->elapsed_ms = GameAudio_GetPosition();
    out->queue_index = GameAudio_GetCurrentIndex();
    out->queue_count = GameAudio_GetEntryCount();
    out->shuffle = GameAudio_IsShuffleEnabled() != 0;
    out->repeat_mode = GameAudio_IsRepeatOne()   ? IAP2_REPEAT_ONE
                       : GameAudio_IsRepeatAll() ? IAP2_REPEAT_ALL
                                                 : IAP2_REPEAT_OFF;

    uint32_t raw[MediaItem_bytes / 4];
    struct MediaItem *item = (struct MediaItem *)raw;
    void *player = rv_player_lock();
    rv_player_current(player, item);
    if (rv_item_valid(item)) {
        void *record = RV_FIELD(item, MediaItem_record, void *);
        uint32_t gen = RV_FIELD(item, MediaItem_generation, uint32_t);
        *record_out = record;
        *gen_out = gen;
        out->has_track = true;
        uint32_t rate = record ? record_rate(RV_FIELD(record, MediaRecord_sample_rate, uint32_t)) : 0;
        out->sample_rate = playback_rate(rate, out->sample_rate);
        out->track_id = record ? record_id(record) : ((uint64_t)gen << 32 | 1);
        out->media_type = (uint8_t)(media_type(record) > 0 ? media_type(record) : 0);
        out->duration_ms = rv_item_value(item, MediaItem_duration_method);
        out->track_number = (uint16_t)rv_item_value(item, MediaItem_track_number_method);
        out->disc_number = (uint16_t)rv_item_value(item, MediaItem_disc_number_method);
        item_text(item, MediaItem_title_method, out->title, sizeof out->title);
        if (!item_text(item, MediaItem_artist_method, out->artist, sizeof out->artist))
            item_text(item, MediaItem_display_artist_method, out->artist, sizeof out->artist);
        item_text(item, MediaItem_album_method, out->album, sizeof out->album);
        item_text(item, MediaItem_display_artist_method, out->album_artist,
                  sizeof out->album_artist);
        item_text(item, MediaItem_genre_method, out->genre, sizeof out->genre);
        item_text(item, MediaItem_composer_method, out->composer, sizeof out->composer);
        if (want_path || record != last_art_record || gen != last_art_gen) {
            uint32_t string[NativeString_bytes / 4];
            struct NativeString *ns = (struct NativeString *)string;
            MediaItem_GetPath(ns, item);
            copy_text(path, path_capacity, NativeString_GetUtf8(ns));
            NativeString_Destroy(ns);
        }
    }
    MediaItem_Destroy(item);
    rv_player_unlock(player);

    /* A play command shows as playing until the player starts. */
    if (out->play_state != IAP2_PLAY_STOPPED) {
        play_grace = 0;
    } else if (out->has_track && play_grace) {
        play_grace--;
        out->play_state = IAP2_PLAY_PLAYING;
    }
}

/* ---- Cover art ---- */

static bool art_read(void *context, void *to, size_t bytes, size_t *got)
{
    uint32_t n = 0;
    int result = rv_file_read(self, context, to, (uint32_t)bytes, &n);
    *got = n;
    return result == RV_OK && n;
}

static bool art_seek(void *context, uint64_t offset)
{
    return offset <= UINT32_MAX && rv_file_seek(self, context, (uint32_t)offset) == RV_OK;
}

/* The picture's own size, kept for the next one when it fits. */
static uint8_t *art_buffer(void *context, size_t bytes)
{
    (void)context;
    if (ui->art_buf && ui->art_cap >= bytes)
        return ui->art_buf;
    if (ui->art_buf)
        rv_free(self, ui->art_buf);
    ui->art_buf = rv_alloc(self, (uint32_t)bytes);
    ui->art_cap = ui->art_buf ? bytes : 0;
    return ui->art_buf;
}

/* The JPEG in the track's file. `path` is the text of MediaItem_GetPath. */
static int extract_artwork(const char *path, size_t *len)
{
    struct rv_file *file = NULL;
    *len = 0;
    if (rv_file_open_path(self, path, &file) != RV_OK)
        return 0;
    struct iap2_art_reader reader = {file, art_read, art_seek, art_buffer};
    uint8_t *data = NULL;
    bool ok = iap2_artwork_extract_jpeg(&reader, IAP2_ARTWORK_MAX_BYTES, &data, len);
    rv_file_close(self, file);
    return ok && *len;
}

/* The cover in the iPod's artwork database as a JPEG in the art buffer:
 * the 320 x 320 thumbnail, else a smaller one. The database holds
 * covers of any source format as RGB565, PNG ones too. */
static int database_cover(uint64_t persistent_id, size_t *len)
{
    static const int16_t formats[] = {ArtworkFormatId_1060, ArtworkFormatId_1055,
                                      ArtworkFormatId_1061};
    *len = 0;
    if (!persistent_id)
        return 0;
    int32_t library = GameMetadata_ArtworkLibraryCreate();
    if (library < 0)
        return 0;
    int32_t image = GameMetadata_ArtworkLibraryGetTrackImage(library, persistent_id);
    for (size_t i = 0; image >= 0 && !*len && i < sizeof formats / sizeof formats[0]; i++) {
        int32_t data = GameMetadata_ImageGetThumbAt(image, formats[i], 1, 0);
        if (data < 0)
            continue;
        uint32_t raw[GameImageFormat_bytes / 4];
        void *format = raw;
        GameMetadata_ImageDataGetFormat(format, data);
        /* A thumbnail that did not load has no header, and its pixel pointer
         * and byte count are not valid. */
        const uint8_t *pixels = GameMetadata_ImageDataGetLoadedHeader(data)
                                    ? GameMetadata_ImageDataGetPixels(data)
                                    : NULL;
        uint32_t width = RV_FIELD(format, GameImageFormat_width, uint32_t);
        uint32_t height = RV_FIELD(format, GameImageFormat_height, uint32_t);
        uint32_t row = RV_FIELD(format, GameImageFormat_row_bytes, uint32_t);
        uint32_t bits = RV_FIELD(format, GameImageFormat_bits_per_pixel, uint32_t);
        uint8_t order = RV_FIELD(format, GameImageFormat_pixel_format, uint8_t);
        if (pixels && bits == 16 && order == GameImagePixelFormat_RGB565 && width && height &&
            width <= COVER_MAX && height <= COVER_MAX && row >= width * 2 &&
            row <= COVER_MAX * 4 && GameMetadata_ImageDataGetByteCount(data) >= row * height) {
            /* Encoded into a passing block; the art buffer keeps only the JPEG. */
            size_t scratch_bytes = (iap2_jpeg_scratch_bytes() + 7) & ~(size_t)7;
            uint8_t *work = rv_alloc(self, (uint32_t)(scratch_bytes + COVER_JPEG_MAX));
            size_t n = work ? iap2_jpeg_encode_rgb565(pixels, row, width, height, COVER_QUALITY,
                                                      work + scratch_bytes, COVER_JPEG_MAX, work)
                            : 0;
            uint8_t *out = n ? art_buffer(NULL, n) : NULL;
            if (out) {
                memcpy(out, work + scratch_bytes, n);
                *len = n;
            }
            if (work)
                rv_free(self, work);
        }
        GameMetadata_ImageDataDestroy(data);
    }
    if (image >= 0)
        GameMetadata_ImageDestroy(image);
    GameMetadata_ArtworkLibraryDestroy(library);
    return *len != 0;
}

/* ---- Library ---- */

static void populate_item(struct iap2_library_item *to, void *record)
{
    uint32_t raw[MediaItem_bytes / 4];
    struct MediaItem *item = (struct MediaItem *)raw;
    memset(to, 0, sizeof *to);
    MediaItem_InitFromRecord(item, record, 0);
    if (rv_item_valid(item)) {
        to->persistent_id = record_id(record);
        to->media_type = (uint8_t)(media_type(record) > 0 ? media_type(record) : 0);
        to->duration_ms = rv_item_value(item, MediaItem_duration_method);
        to->track_number = (uint16_t)rv_item_value(item, MediaItem_track_number_method);
        to->disc_number = (uint16_t)rv_item_value(item, MediaItem_disc_number_method);
        item_text(item, MediaItem_title_method, to->title, sizeof to->title);
        if (!item_text(item, MediaItem_artist_method, to->artist, sizeof to->artist))
            item_text(item, MediaItem_display_artist_method, to->artist, sizeof to->artist);
        item_text(item, MediaItem_album_method, to->album, sizeof to->album);
        item_text(item, MediaItem_display_artist_method, to->album_artist, sizeof to->album_artist);
        item_text(item, MediaItem_genre_method, to->genre, sizeof to->genre);
        item_text(item, MediaItem_composer_method, to->composer, sizeof to->composer);
    }
    MediaItem_Destroy(item);
}

/* The playlists the car lists: Apple's games metadata, without On-The-Go. */
static size_t read_playlists(void)
{
    size_t n = 0;
    int32_t lib = GameMetadata_LibraryCreate();
    if (lib < 0)
        return 0;
    uint32_t count = GameMetadata_LibraryGetPlaylistCount(lib);
    if (count > 256)
        count = 256;
    size_t want = count < IAP2_LIB_MAX_PLAYLISTS ? count : IAP2_LIB_MAX_PLAYLISTS;
    if (want > ui->lib_begin_cap) {
        if (ui->lib_begin_lists)
            rv_free(self, ui->lib_begin_lists);
        ui->lib_begin_lists = rv_alloc(self, (uint32_t)(want * sizeof *ui->lib_begin_lists));
        ui->lib_begin_cap = ui->lib_begin_lists ? want : 0;
    }
    for (uint32_t i = 0; i < count && n < ui->lib_begin_cap; i++) {
        int32_t pl = GameMetadata_LibraryGetPlaylistAt(lib, i);
        if (pl < 0)
            continue;
        uint16_t tracks = GameMetadata_PlaylistGetCount(pl);
        uint64_t id = GameMetadata_PlaylistGetPersistentId(pl);
        if (!GameMetadata_PlaylistIsOnTheGo(pl) && tracks && id) {
            struct iap2_library_playlist *to = ui->lib_begin_lists + n++;
            memset(to, 0, sizeof *to);
            to->persistent_id = id;
            /* The car gets at most LIST_MAX of its tracks. */
            to->track_count = tracks < LIST_MAX ? tracks : LIST_MAX;
            uint32_t bytes = sizeof to->name - 1;
            GameMetadata_PlaylistCopyName(pl, to->name, &bytes);
            to->name[sizeof to->name - 1] = 0;
            if (!to->name[0])
                copy_text(to->name, sizeof to->name, "Playlist");
        }
        GameMetadata_PlaylistDestroy(pl);
    }
    GameMetadata_LibraryDestroy(lib);
    return n;
}

static void step_library(uint8_t phase)
{
    uint32_t irq = rv_irq_save();
    uint8_t active = ui->lib_active, begin_state = ui->lib_begin_state,
            batch_state = ui->lib_batch_state;
    uint32_t gen = ui->lib_gen;
    rv_irq_restore(irq);
    if (!active)
        return;

    void *td;
    if (ui_lib_gen != gen) {
        if (begin_state != SLOT_IDLE || !library(&td, NULL, NULL))
            return;
        /* The revision tells the car whether its copy is current. */
        uint32_t total = 0, hash = 2166136261u;
        void *record = RV_FIELD(td, TrackData_records, void *);
        for (uint32_t steps = 0; steps < RECORD_STEPS && valid_record(record, td); steps++) {
            if (audio_record(record)) {
                total++;
                hash = fnv1a_u64(hash, record_id(record));
            }
            record = RV_FIELD(record, MediaRecord_next, void *);
        }
        char revision[IAP2_LIB_REVISION_MAX];
        rv_format(revision, sizeof revision, "%08lx-%lu", (unsigned long)hash,
                  (unsigned long)total);
        size_t lists = read_playlists();
        irq = rv_irq_save();
        if (ui->lib_active && ui->lib_gen == gen && ui->lib_begin_state == SLOT_IDLE) {
            ui->lib_begin_gen = gen;
            ui->lib_begin_total = total;
            copy_text(ui->lib_begin_rev, sizeof ui->lib_begin_rev, revision);
            ui->lib_begin_list_count = lists;
            ui->lib_begin_state = SLOT_READY;
            ui_lib_gen = gen;
            ui_lib_cursor = RV_FIELD(td, TrackData_records, void *);
            ui_lib_next_batch = 1;
            ui_lib_done = 0;
        }
        rv_irq_restore(irq);
        return;
    }

    if (begin_state != SLOT_IDLE || ui_lib_done || batch_state != SLOT_IDLE)
        return;
    if (phase == IAP2_LIB_PLAYLIST_RECORDS || phase == IAP2_LIB_PLAYLIST_XFER ||
        phase == IAP2_LIB_DONE) {
        ui_lib_done = 1;
        return;
    }
    if (phase != IAP2_LIB_STREAMING_TRACKS)
        return;
    if (!ui->lib_batch)
        ui->lib_batch = rv_alloc(self, LIB_BATCH * sizeof *ui->lib_batch);
    if (!ui->lib_batch)
        return;
    size_t n = 0;
    int eof = 1;
    if (library(&td, NULL, NULL)) {
        void *record = ui_lib_cursor;
        TrackData_AcquireStringCaches(td);
        for (uint32_t scanned = 0; n < LIB_BATCH && scanned < 4096 && valid_record(record, td);
             scanned++) {
            if (audio_record(record))
                populate_item(ui->lib_batch + n++, record);
            record = RV_FIELD(record, MediaRecord_next, void *);
        }
        TrackData_ReleaseStringCaches(td);
        eof = !valid_record(record, td);
        ui_lib_cursor = record;
    }
    irq = rv_irq_save();
    if (ui->lib_active && ui->lib_gen == gen && ui->lib_batch_state == SLOT_IDLE) {
        ui->lib_batch_gen = gen;
        ui->lib_batch_id = ui_lib_next_batch++;
        ui->lib_batch_count = n;
        ui->lib_batch_eof = eof;
        ui->lib_batch_state = SLOT_READY;
        ui_lib_done = eof;
    }
    rv_irq_restore(irq);
}

static void step_playlist_keys(void)
{
    uint32_t irq = rv_irq_save();
    if (ui->pl_pending && (!ui->lib_active || ui->pl_gen != ui->lib_gen))
        ui->pl_pending = 0;
    int go = ui->pl_pending && ui->pl_state == SLOT_IDLE;
    uint32_t gen = ui->pl_gen;
    size_t index = ui->pl_index;
    uint64_t id = ui->pl_id;
    rv_irq_restore(irq);
    if (!go)
        return;
    size_t n = 0, found = 0;
    void *td;
    struct MediaList **lists;
    uint32_t count;
    drop_matches();
    if (library(&td, &lists, &count))
        list_records(find_list(lists, count, id), td, &(struct walk){0});
    found = matched_count;
    /* The block stays for the next playlist when that one fits. */
    if (!ui->pl_keys || found > ui->pl_keys_cap) {
        if (ui->pl_keys)
            rv_free(self, ui->pl_keys);
        ui->pl_keys = list_block(found, sizeof *ui->pl_keys, &ui->pl_keys_cap);
    }
    for (size_t i = 0; ui->pl_keys && i < found && n < ui->pl_keys_cap; i++)
        ui->pl_keys[n++] = record_id(matched[i]);
    drop_matches();
    if (!ui->pl_keys)
        return;
    irq = rv_irq_save();
    if (ui->lib_active && ui->lib_gen == gen && ui->pl_pending && ui->pl_gen == gen &&
        ui->pl_state == SLOT_IDLE) {
        ui->pl_pending = 0;
        ui->pl_slot_gen = gen;
        ui->pl_slot_index = index;
        ui->pl_slot_count = n;
        ui->pl_state = SLOT_READY;
    }
    rv_irq_restore(irq);
}

/* The car's queue follows the playing list once it stays the same for ten
 * polls. A car that starts Now Playing again gets the list again. */
static void step_queue(uint32_t connection, const struct iap2_session_summary *summary)
{
    if (connection != last_q_connection || summary->now_playing_starts != last_q_start) {
        last_q_connection = connection;
        last_q_start = summary->now_playing_starts;
        q_seen_sig = q_sent_sig = q_stable = 0;
    }
    if (!summary->now_playing_active || !(summary->playback_mask & 1u << 0x0e))
        return;
    void *td;
    if (!library(&td, NULL, NULL))
        return;
    void *player = rv_player_lock();
    void *view = (uint8_t *)player + MediaPlayer_playback_view;
    struct MediaList *list =
        MediaListView_IsValid(view) ? RV_FIELD(view, MediaListView_list, struct MediaList *) : NULL;
    struct MediaEntry *root = list ? RV_FIELD(list, MediaList_root, struct MediaEntry *) : NULL;
    if (!root) {
        rv_player_unlock(player);
        return;
    }
    uint32_t count = RV_FIELD(root, MediaEntry_groups, uint32_t);
    uint32_t sig = (uint32_t)(uintptr_t)list ^ count * 2654435761u ^
                   ((uint32_t)RV_FIELD(list, MediaList_flags, uint8_t) << 8 |
                    RV_FIELD(list, MediaList_order_flags, uint8_t));
    if (count && count <= RECORD_STEPS) {
        struct MediaEntry *first = PlaybackList_GetEntryByIndex(view, 0);
        struct MediaEntry *last = count > 1 ? PlaybackList_GetEntryByIndex(view, count - 1) : first;
        void *r0 = first ? RV_FIELD(first, MediaEntry_song_record, void *) : NULL;
        void *r1 = last ? RV_FIELD(last, MediaEntry_song_record, void *) : NULL;
        if (valid_record(r0, td))
            sig ^= (uint32_t)(uintptr_t)r0 * 16777619u;
        if (valid_record(r1, td))
            sig ^= (uint32_t)(uintptr_t)r1 * 2166136261u;
    }
    if (!sig)
        sig = 1;
    uint32_t irq;
    int state;
    if (sig != q_seen_sig) {
        q_seen_sig = sig;
        q_stable = 0;
        goto unlock;
    }
    if (q_stable < 10) {
        q_stable++;
        goto unlock;
    }
    irq = rv_irq_save();
    state = ui->q_state;
    rv_irq_restore(irq);
    if (sig == q_sent_sig || state != SLOT_IDLE)
        goto unlock;
    /* The block stays for the next queue when that one fits. */
    if (count && count <= LIST_MAX && count > ui->q_keys_cap) {
        if (ui->q_keys)
            rv_free(self, ui->q_keys);
        ui->q_keys = list_block(count, sizeof *ui->q_keys, &ui->q_keys_cap);
    }
    int fits = count && count <= ui->q_keys_cap && ui->q_keys;
    size_t n = 0;
    for (uint32_t i = 0; fits && i < count && n < ui->q_keys_cap; i++) {
        struct MediaEntry *e = PlaybackList_GetEntryByIndex(view, i);
        void *record = e ? RV_FIELD(e, MediaEntry_song_record, void *) : NULL;
        if (valid_record(record, td))
            ui->q_keys[n++] = record_id(record);
    }
    rv_player_unlock(player);
    irq = rv_irq_save();
    if (ui->q_state == SLOT_IDLE) {
        ui->q_slot_sig = sig;
        ui->q_slot_count = n;
        ui->q_state = SLOT_READY;
    }
    rv_irq_restore(irq);
    q_sent_sig = sig;
    return;
unlock:
    rv_player_unlock(player);
}

static void free_idle(void **block, uint8_t *state)
{
    uint32_t irq = rv_irq_save();
    int idle = *state == SLOT_IDLE;
    rv_irq_restore(irq);
    if (*block && idle) {
        rv_free(self, *block);
        *block = NULL;
    }
}

void media_poll(struct media *m, int active, uint32_t connection,
                const struct iap2_session_summary *summary, uint32_t playback, uint8_t rates)
{
    ui = m;
    playing_rate = playback;
    playing_rates = rates;
    uint32_t irq = rv_irq_save();
    uint32_t mask = ui->actions;
    int has_seek = ui->seek_valid;
    int has_jump = ui->jump_valid;
    uint32_t jump = ui->jump_index, jump_at = ui->jump_ms;
    uint32_t ms = ui->seek_ms;
    ui->actions = 0;
    ui->seek_valid = 0;
    ui->jump_valid = 0;
    rv_irq_restore(irq);

    if (!active) {
        last_art_record = NULL;
        last_art_gen = last_art_connection = 0;
        ui_lib_gen = 0;
        ui_lib_cursor = NULL;
        ui_lib_next_batch = 0;
        ui_lib_done = 0;
        q_seen_sig = q_sent_sig = q_stable = last_q_connection = 0;
        /* A cover or list published after the unplug has no taker. */
        irq = rv_irq_save();
        if (ui->art_state == SLOT_READY)
            ui->art_state = SLOT_IDLE;
        if (ui->lib_batch_state == SLOT_READY)
            ui->lib_batch_state = SLOT_IDLE;
        if (ui->pl_state == SLOT_READY)
            ui->pl_state = SLOT_IDLE;
        if (ui->q_state == SLOT_READY)
            ui->q_state = SLOT_IDLE;
        rv_irq_restore(irq);
        free_idle((void **)&ui->art_buf, &ui->art_state);
        if (!ui->art_buf)
            ui->art_cap = 0;
        free_idle((void **)&ui->lib_batch, &ui->lib_batch_state);
        free_idle((void **)&ui->pl_keys, &ui->pl_state);
        if (!ui->pl_keys)
            ui->pl_keys_cap = 0;
        free_idle((void **)&ui->q_keys, &ui->q_state);
        if (!ui->q_keys)
            ui->q_keys_cap = 0;
        free_idle((void **)&ui->lib_begin_lists, &ui->lib_begin_state);
        if (!ui->lib_begin_lists)
            ui->lib_begin_cap = 0;
        return;
    }

    if (mask || has_seek)
        dispatch_remote(mask, has_seek, ms);
    if (has_jump)
        dispatch_jump(jump, jump_at);
    dispatch_play();

    void *record;
    uint32_t gen;
    poll_media(&ui->polled, ui->path, sizeof ui->path, &record, &gen,
               connection != last_art_connection);

    int art_ready = 0, art_drop = 0;
    size_t len = 0;
    if (ui->polled.has_track && record) {
        if (record != last_art_record || gen != last_art_gen || connection != last_art_connection) {
            irq = rv_irq_save();
            int idle = ui->art_state == SLOT_IDLE;
            rv_irq_restore(irq);
            if (idle) {
                /* The song file's JPEG, else the iPod's copy of the cover. */
                art_ready = extract_artwork(ui->path, &len) ||
                            database_cover(read_u64(record, MediaRecord_dbid), &len);
                last_art_record = record;
                last_art_gen = gen;
                last_art_connection = connection;
            } else {
                art_drop = 1;
            }
        }
    } else if (last_art_record) {
        art_drop = 1;
        last_art_record = NULL;
        last_art_gen = 0;
    }

    irq = rv_irq_save();
    ui->shared_media = ui->polled;
    ui->shared_media_gen++;
    ui->polled_connection = connection;
    if (art_ready && ui->art_state == SLOT_IDLE) {
        ui->art_key = ui->polled.track_id;
        ui->art_len = len;
        ui->art_state = SLOT_READY;
        ui->art_cancel = 0;
    } else if (art_drop && ui->art_state != SLOT_IDLE) {
        ui->art_cancel = 1;
    }
    rv_irq_restore(irq);

    step_library(summary->lib_phase);
    step_playlist_keys();
    step_queue(connection, summary);
}

void media_free(struct media *m)
{
    media_disconnect(m);
    void *blocks[] = {m->art_buf, m->lib_batch, m->pl_keys, m->q_keys, m->lib_begin_lists, m};
    for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; i++)
        if (blocks[i])
            rv_free(self, blocks[i]);
}
