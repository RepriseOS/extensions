/* SPDX-License-Identifier: GPL-3.0-only */

/* Song Covers: the rows of the Songs list and of playlists get the row style of the
 * Albums list, with the song's cover on the left.
 *
 * Apple's lists have all the parts. A row's style comes from its ITEM row, or from
 * Property_Layout where the model picks it. The cover is Property_RowArtwork, which
 * the row's SORC has to bind. The list's artwork session loads covers in the
 * background. For the songs of music videos it has a source that finds a cover by song
 * row. The songs here use that one. */

#include "osos-2.0.5.h"
#include "service.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "rv_media.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

enum {
    SOURCES = 12,
    CHANGES = 24,
    BINDINGS = 8,
    STYLES = 8,
    ROWS = 8, /* more than the rows on screen */
};

/* The SORCs that got a cover. */
static uint32_t sources[SOURCES];

/* The changed words of Apple's rows. */
static struct {
    uint32_t *word, stock;
} changes[CHANGES];

/* The rows above the songs, in the height of a row with a cover. An icon goes to the
 * left, where the Playlists list has its icons. */
static const struct action {
    uint32_t row, style, icon, icon_selected;
} actions[] = {
    {RES_MediaLists_Genius_Refresh_Item, MenuRowStyle_IconTitle,
     RES_Media_Genius_Refresh_Image, RES_Media_Genius_Refresh_Hi_Image},
    {RES_MediaLists_Genius_Save_Item, MenuRowStyle_IconTitleSubmenu,
     RES_Playlist_Saved_Genius_Icon, RES_Playlist_Saved_Genius_Icon},
    {RES_MediaLists_GeniusPlaylist_Refresh_Item, MenuRowStyle_IconTitle,
     RES_Media_Genius_Refresh_Image, RES_Media_Genius_Refresh_Hi_Image},
    {RES_MediaLists_NestedPlaylists_Save_Item, MenuRowStyle_Icon,
     RES_Playlist_Regular_Icon, RES_Playlist_Regular_Icon},
    {RES_MediaLists_NestedPlaylists_Clear_Item, MenuRowStyle_Icon, 0, 0},
};

struct binding {
    uint32_t bytes, type, service, property, destination;
};

static int shows_songs(const struct binding *title)
{
    return title->service == Service_MediaListSelection &&
           title->destination == SourceDestination_Title &&
           (title->property == Property_SongTitle ||
            title->property == Property_NestedPlaylistRow ||
            title->property == Property_GeniusSongTitle);
}

/* Adds bindings to a SORC. The bank keeps a copy of the result. */
static int bind(uint32_t id, const struct binding *added, uint32_t count)
{
    struct {
        uint32_t count;
        struct binding bindings[BINDINGS];
    } next;

    uint32_t bytes = 0;
    void *bank = UI_GetResourceBank();
    const uint32_t *stock = ResourceBank_GetResource(bank, Resource_SORC, id, &bytes);
    int slot = 0;
    while (slot < SOURCES && sources[slot])
        if (sources[slot++] == id)
            return 1;
    if (slot == SOURCES || !stock || stock[0] + count > BINDINGS ||
        bytes != 4 + stock[0] * sizeof(struct binding))
        return 0;
    memcpy(&next, stock, bytes);
    memcpy(next.bindings + next.count, added, count * sizeof *added);
    next.count += count;
    ResourceBank_SetResource(bank, Resource_SORC, id, &next,
                             bytes + count * sizeof *added);
    sources[slot] = id;
    return 1;
}

#define BINDING(service_, property_, destination_)                                     \
    {sizeof(struct binding) - 8, Resource_SORC, service_, property_, destination_}

static int bind_cover(uint32_t id)
{
    static const struct binding cover = BINDING(
        Service_MediaListSelection, Property_RowArtwork, SourceDestination_RowBitmap);
    uint32_t bytes = 0;
    const uint32_t *stock =
        ResourceBank_GetResource(UI_GetResourceBank(), Resource_SORC, id, &bytes);
    return stock && bytes >= 4 + sizeof(struct binding) &&
           shows_songs((const struct binding *)(stock + 1)) && bind(id, &cover, 1);
}

/* The property of an icon is its image. icon_property answers it. */
static void bind_icon(uint32_t id, const struct action *action)
{
    const struct binding icons[] = {
        BINDING(Service_MediaListSelection, action->icon,
                SourceDestination_RowIconBitmap),
        BINDING(Service_MediaListSelection, action->icon_selected,
                SourceDestination_RowIconSelectedBitmap),
    };
    if (action->icon)
        bind(id, icons, 2);
}

/* The change is made in Apple's row, where MenuItem_SetVisible keeps the row's
 * visibility too. */
static void change(uint32_t *word, uint32_t value)
{
    for (int i = 0; *word != value && i < CHANGES; i++)
        if (!changes[i].word) {
            changes[i].word = word;
            changes[i].stock = *word;
            *word = value;
        }
}

/* A list takes a row of its ITEM resource: (list, row, bytes, metadata). */
static uint32_t append_row(uint32_t list, uint32_t data, uint32_t bytes,
                           uint32_t metadata, const void *next)
{
    if (RV_FIELD(list, ResourceBlockList_type, uint32_t) == Resource_ITEM &&
        bytes == MenuRow_bytes) {
        uint32_t *style = &RV_FIELD(data, MenuRow_style, uint32_t);
        uint32_t id = RV_FIELD(data, MenuRow_id, uint32_t);
        uint32_t source = RV_FIELD(data, MenuRow_title, uint32_t);
        for (unsigned i = 0; i < sizeof actions / sizeof *actions; i++)
            if (id == actions[i].row) {
                /* A row that is not from a model reads only its first binding. */
                uint32_t *model = &RV_FIELD(data, MenuRow_title_from_model, uint32_t);
                bind_icon(source, &actions[i]);
                change(model, (*model & ~0xffu) | 1);
                change(style, actions[i].style);
            }
        if (*style == MenuRowStyle_ModelLayout)
            bind_cover(source);
        else if (*style == MenuRowStyle_TwoLine && bind_cover(source))
            change(style, MenuRowStyle_Artwork);
    }
    return rv_hook_next(next, list, data, bytes, metadata, 0, 0);
}

static int category_of(uint32_t selection)
{
    return RV_FIELD(selection, MediaListSelection_category, uint8_t);
}

static int lists_songs(int category)
{
    return category == MediaListCategory_Songs ||
           category == MediaListCategory_NestedPlaylists ||
           category == MediaListCategory_Genius;
}

/* A list of songs is on screen, and its first cover starts the session. It runs until
 * the slide to the next screen has ended, so that the list leaves with its covers. */
static int waiting, started, leaving;

/* The list of another extension, until a list of Apple's opens. */
static const struct song_covers_list *guest;
static void *guest_controller;

static int in_view(const void *controller)
{
    const void *navigator = Navigator_Get();
    return controller && navigator &&
           RV_FIELD(navigator, Navigator_top_controller, void *) == controller;
}

static int artwork_active(uint32_t selection)
{
    return RV_FIELD(selection, MediaListSelection_artwork_active, uint8_t);
}

static void stop_covers(void)
{
    if (started)
        MediaListSelection_StopArtwork(MediaListSelection_GetInstance());
    started = leaving = 0;
}

static uint32_t genius_count(void)
{
    uintptr_t count = 0;
    MediaListSelection_GetProperty(MediaListSelection_GetInstance(), Property_Count,
                                   Property_GeniusSongTitle, &count);
    return count;
}

/* A song of the list on screen. The caller destroys the item. */
static int get_song(uint32_t selection, uint32_t song, struct MediaItem *item)
{
    if (guest) {
        MediaItem_InitFromRecord(item, NULL, 0);
        guest->song(song, item);
        return MediaItem_IsValid(item);
    }
    void *model = LibraryModelRef_Get((uint8_t *)selection + MediaListSelection_model);
    if (category_of(selection) != MediaListCategory_Genius && model) {
        rv_model_item(model, (int32_t)song, item);
    } else {
        MediaItem_InitFromRecord(item, NULL, 0);
        if (category_of(selection) == MediaListCategory_Genius && song < genius_count())
            Genius_GetItem(Genius_GetInstance(), song, item);
    }
    return MediaItem_IsValid(item);
}

/* The songs drawn since the session started over, the song in the middle of the covers
 * it loads, and a song asked for in another place. */
static struct {
    uint32_t song_plus_1;
    uint64_t dbid;
} drawn[ROWS];

static int32_t centre, asked;

/* The songs of another list can come from the same source, so the session has to start
 * over even where the source stays. */
static void select_song_covers(uint32_t selection)
{
    memset(drawn, 0, sizeof drawn);
    centre = asked = -1;
    RV_FIELD(selection, MediaListSelection_artwork_category, uint8_t) = 0;
    MediaListSelection_SelectArtworkSource((void *)selection,
                                           MediaListCategory_MusicVideos);
}

static int has_covers(uint32_t category)
{
    switch (category) {
    case MediaListCategory_MusicVideos:
    case MediaListCategory_Albums:
    case MediaListCategory_Audiobooks:
    case MediaListCategory_TVShows:
    case MediaListCategory_Podcasts:
    case MediaListCategory_iTunesU:
    case MediaListCategory_Movies:
    case MediaListCategory_Rentals:
        return 1;
    }
    return 0;
}

static void start_covers(uint32_t selection)
{
    waiting = 0;
    if (!artwork_active(selection)) {
        MediaListSelection_StartArtwork((void *)selection);
        started = 1;
    }
    select_song_covers(selection);
}

/* The session holds covers by row. A song removed from On-The-Go or a new Genius list
 * moves other songs into the rows. */
static void check_song(uint32_t selection, uint32_t song)
{
    uint32_t storage[MediaItem_bytes / 4];
    struct MediaItem *item = (struct MediaItem *)storage;
    uint64_t dbid = get_song(selection, song, item) ? MediaItem_GetDbid(item) : 0;
    MediaItem_Destroy(item);
    if (!dbid)
        return;
    if (drawn[song % ROWS].song_plus_1 == song + 1 && drawn[song % ROWS].dbid != dbid) {
        select_song_covers(selection);
        asked = (int32_t)song; /* it can be the only row that is drawn */
    }
    drawn[song % ROWS].song_plus_1 = song + 1;
    drawn[song % ROWS].dbid = dbid;
}

static int near(int32_t song, int32_t other)
{
    return other >= 0 && song - other > -ROWS && song - other < ROWS;
}

/* The session loads the covers around one song. Apple's lists with covers move it with
 * the cursor, the lists of songs do not. A move during the loading can leave out songs
 * between the two places, and a list that opens can ask once for a row further down.
 * Two songs in a row from another place move the session. */
static void move_covers(int32_t song)
{
    if (near(song, centre)) {
        asked = -1;
        return;
    }
    if (!near(song, asked)) {
        asked = song;
        return;
    }
    ArtworkSession_Center(ListArtworkSession_Get(), centre < 0,
                          centre < 0 ? song : song - centre);
    centre = song;
    asked = -1;
}

/* The list on screen changed. */
static uint32_t select_source(uint32_t selection, uint32_t category, const void *next)
{
    guest = NULL;
    if (leaving && lists_songs(category))
        stop_covers();
    else if (started && has_covers(category)) {
        /* Apple's screen has the session now and stops it. Music videos have the same
         * source, which has to start over. */
        started = leaving = 0;
        RV_FIELD(selection, MediaListSelection_artwork_category, uint8_t) = 0;
    }
    waiting = lists_songs(category) && !started;
    uint32_t result = rv_hook_next(next, selection, category, 0, 0, 0, 0);
    if (started && lists_songs(category))
        select_song_covers(selection);
    return result;
}

/* A list out of view can still ask for its rows. */
static void show_guest(const struct song_covers_list *list, void *controller)
{
    if (!in_view(controller))
        return;
    guest_controller = controller;
    if (list == guest)
        return;
    stop_covers();
    guest = list;
}

/* A screen goes out of view. Now Playing opens with a second screen under it. */
static uint32_t leave_screen(uint32_t controller, const void *next)
{
    waiting = 0;
    leaving = started;
    return rv_hook_next(next, controller, 0, 0, 0, 0, 0);
}

static uint32_t end_transition(uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                               const void *next)
{
    if (leaving && guest && in_view(guest_controller))
        leaving = 0; /* back before the slide away from it had ended */
    else if (leaving)
        stop_covers();
    return rv_hook_next(next, a, b, c, d, 0, 0);
}

/* An icon of the rows above the songs, loaded each time as Apple's list does. */
static int icon_property(uint32_t type, uint32_t property, uint32_t out)
{
    static uint32_t icons[2][Bitmap_bytes / 4];
    static uint8_t built;
    if (type != Property_Drawable)
        return 0;
    for (unsigned i = 0; i < sizeof actions / sizeof *actions; i++) {
        int selected = property == actions[i].icon_selected;
        if (!property || (property != actions[i].icon && !selected))
            continue;
        const void *image =
            ResourceService_GetBitmap(UI_GetResourceService(), property);
        if (!image)
            return 0;
        if (!built) {
            Bitmap_Construct(icons[0]);
            Bitmap_Construct(icons[1]);
            built = 1;
        }
        Bitmap_LoadResource(icons[selected], image, 0, 0);
        *(void **)out = icons[selected];
        return 1;
    }
    return 0;
}

static uint32_t row_property(uint32_t selection, uint32_t type, uint32_t property,
                             uint32_t row, const void *next, uint32_t out)
{
    int category = category_of(selection);
    if (icon_property(type, property, out))
        return 1;
    if (property == Property_RowArtwork &&
        (guest || lists_songs(category) || leaving)) {
        if (guest ? in_view(guest_controller) && !artwork_active(selection) : waiting)
            start_covers(selection);
        uint8_t *all_row = &RV_FIELD(selection, MediaListSelection_all_row, uint8_t);
        uint8_t stock_all_row = *all_row;
        void **model = &RV_FIELD(selection, MediaListSelection_model, void *);
        void *stock_model = *model;
        uint8_t *enabled =
            &RV_FIELD(selection, MediaListSelection_row_artwork_enabled, uint8_t);
        uint8_t stock_enabled = *enabled;
        if (guest) {
            /* The firmware answers only with a model. It has none before the first list
             * of Apple's opens. The cover comes from the session. */
            static uint32_t block[LibraryModelRefBlock_bytes / 4];
            block[LibraryModelRefBlock_count / 4] = 1;
            if (!stock_model)
                *model = block;
            *all_row = 0;
            *enabled = 1; /* Search turns it off, also for the screens over it */
        }
        int32_t song = (int32_t)row - *all_row;
        if (!leaving && song >= 0 && artwork_active(selection)) {
            check_song(selection, (uint32_t)song);
            if (row) /* the list asks for its first row at any position */
                move_covers(song);
        }
        /* The firmware answers only the categories that have covers. As Albums, a
         * song without one gets the stock picture of an album. */
        RV_FIELD(selection, MediaListSelection_category, uint8_t) =
            MediaListCategory_Albums;
        uint32_t result = rv_hook_next(next, selection, type, property, row, out, 0);
        RV_FIELD(selection, MediaListSelection_category, uint8_t) = (uint8_t)category;
        *all_row = stock_all_row;
        *model = stock_model;
        *enabled = stock_enabled;
        return result;
    }
    uint32_t result = rv_hook_next(next, selection, type, property, row, out, 0);
    if (type == Property_Layout && property == Property_NestedPlaylistRow &&
        *(uint32_t *)out == MenuRowStyle_TwoLine)
        *(uint32_t *)out = MenuRowStyle_Artwork;
    return result;
}

/* The row styles a list builds, up to a 0. */
static uint32_t list_property(uint32_t selection, uint32_t type, uint32_t property,
                              uint32_t out, const void *next)
{
    static uint32_t styles[STYLES + 1];
    if (icon_property(type, property, out))
        return 1;
    uint32_t result = rv_hook_next(next, selection, type, property, out, 0, 0);
    if (type != Property_LayoutSet || property != Property_NestedPlaylistRow || !result)
        return result;
    const uint32_t *stock = *(const uint32_t **)out;
    for (int i = 0; i < STYLES; i++) {
        styles[i] = stock[i] == MenuRowStyle_TwoLine ? MenuRowStyle_Artwork : stock[i];
        if (!stock[i]) {
            *(const uint32_t **)out = styles;
            break;
        }
    }
    return result;
}

/* Apple's source reads the songs of the library's main list. Genius lists and the lists
 * of Album Artists have their own. */
static uint32_t song_count(uint32_t provider, const void *next)
{
    uintptr_t selection = (uintptr_t)MediaListSelection_GetInstance();
    uint32_t own[SongArtworkProvider_bytes / 4];
    int category = category_of(selection);
    if (guest)
        return guest->count();
    if (category == MediaListCategory_Genius)
        return genius_count();
    if (lists_songs(category)) {
        memcpy(own, (void *)provider, sizeof own);
        RV_FIELD(own, SongArtworkProvider_model, void *) =
            LibraryModelRef_Get((uint8_t *)selection + MediaListSelection_model);
        provider = (uintptr_t)own;
    }
    return rv_hook_next(next, provider, 0, 0, 0, 0, 0);
}

static uint32_t song_cover(uint32_t provider, uint32_t song, const void *next)
{
    uintptr_t selection = (uintptr_t)MediaListSelection_GetInstance();
    if (!guest && !lists_songs(category_of(selection)))
        return rv_hook_next(next, provider, song, 0, 0, 0, 0);
    uint32_t storage[MediaItem_bytes / 4], cover = 0;
    struct MediaItem *item = (struct MediaItem *)storage;
    if (get_song(selection, song, item) && MediaItem_HasArtwork(item))
        cover = MediaItem_GetArtworkId(item);
    MediaItem_Destroy(item);
    return cover;
}

/* The added bindings stay in the bank. Apple's styles do not read them. */
static void unload(void)
{
    stop_covers();
    for (int i = 0; i < CHANGES && changes[i].word; i++)
        *changes[i].word = changes[i].stock;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ResourceBlockList_AppendBorrowedBlock_call, append_row),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_SelectArtworkSource_call, select_source),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_IndexedProperty_slot, row_property),
    RV_HOOK_FILTER(RV_SITE_MediaListSelection_Property_slot, list_property),
    RV_HOOK_FILTER(RV_SITE_SongArtworkProvider_GetCount_slot, song_count),
    RV_HOOK_FILTER(RV_SITE_SongArtworkProvider_GetArtworkId_slot, song_cover),
    RV_HOOK_FILTER(RV_SITE_Navigator_Push_Cover_call, leave_screen),
    RV_HOOK_FILTER(RV_SITE_Navigator_PopControllers_Leave_call, leave_screen),
    RV_HOOK_FILTER(RV_SITE_UI_FinishTransition_NotifyLayoutChanged_call,
                   end_transition),
};

static const struct song_covers_service service = {.show = show_guest};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .unload = unload,
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    (void)handle;
    return &extension;
}
