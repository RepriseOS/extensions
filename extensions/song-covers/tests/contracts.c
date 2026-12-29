/* SPDX-License-Identifier: GPL-3.0-only */

/* The rows of Apple's lists take a cover and get their own words back, and the artwork
 * session runs from the first cover to the end of the slide that leaves the list. */

#include <assert.h>
#include "main.c"

static uint8_t selection[MediaListSelection_playlist_order];
static int starts, stops, selects, selected_source, genius_songs, has_art = 1;
/* What Apple's function finds while it runs. */
static uint8_t property_category, property_all_row, property_enabled;
static void *property_model;
static uint32_t answer; /* what it writes for a layout */
static const uint32_t *answer_set;

/* The resource bank: one SORC per id. */
static struct sorc {
    uint32_t id, bytes, words[1 + BINDINGS * 5];
    int changed;
} bank[8];

static struct sorc *find(uint32_t id)
{
    for (int i = 0; i < 8; i++)
        if (bank[i].id == id)
            return &bank[i];
    return NULL;
}

static void put(int i, uint32_t id, uint32_t property)
{
    const uint32_t words[] = {
        1,        sizeof(struct binding) - 8, Resource_SORC, Service_MediaListSelection,
        property, SourceDestination_Title};
    bank[i].id = id;
    bank[i].bytes = sizeof words;
    bank[i].changed = 0;
    memcpy(bank[i].words, words, sizeof words);
}

void *UI_GetResourceBank(void)
{
    return bank;
}

void *UI_GetResourceService(void)
{
    return bank;
}

void *ResourceBank_GetResource(void *b, uint32_t type, uint32_t id, uint32_t *bytes)
{
    assert(b == bank && type == Resource_SORC);
    struct sorc *s = find(id);
    if (!s)
        return NULL;
    *bytes = s->bytes;
    return s->words;
}

void ResourceBank_SetResource(void *b, uint32_t type, uint32_t id, const void *data,
                              uint32_t bytes)
{
    assert(b == bank && type == Resource_SORC);
    struct sorc *s = find(id);
    assert(s && !s->changed && bytes <= sizeof s->words);
    memcpy(s->words, data, bytes);
    s->bytes = bytes;
    s->changed = 1;
}

void *MediaListSelection_GetInstance(void)
{
    return selection;
}

void MediaListSelection_StartArtwork(void *s)
{
    assert(!RV_FIELD(s, MediaListSelection_artwork_active, uint8_t));
    RV_FIELD(s, MediaListSelection_artwork_active, uint8_t) = 1;
    starts++;
}

void MediaListSelection_StopArtwork(void *s)
{
    RV_FIELD(s, MediaListSelection_artwork_active, uint8_t) = 0;
    stops++;
}

uint32_t MediaListSelection_SelectArtworkSource(void *s, uint32_t category)
{
    assert(!RV_FIELD(s, MediaListSelection_artwork_category, uint8_t));
    RV_FIELD(s, MediaListSelection_artwork_category, uint8_t) = (uint8_t)category;
    selected_source = (int)category;
    selects++;
    return 1;
}

static int active(void)
{
    return selection[MediaListSelection_artwork_active];
}

/* The artwork session: the song in its middle. */
static int middle, moves;

void *ListArtworkSession_Get(void)
{
    return bank;
}

int ArtworkSession_Center(void *artwork, int absolute, int value)
{
    assert(artwork == bank && active());
    middle = absolute ? value : middle + value;
    moves++;
    return 1;
}

int MediaListSelection_GetProperty(void *s, uint32_t type, uint32_t property,
                                   uintptr_t *out)
{
    assert(s == selection && type == Property_Count &&
           property == Property_GeniusSongTitle);
    *out = (uintptr_t)genius_songs;
    return 1;
}

void *ResourceService_GetBitmap(void *service, uint32_t id)
{
    (void)service, (void)id;
    return bank;
}

void *Bitmap_Construct(void *bitmap)
{
    return bitmap;
}

void Bitmap_LoadResource(void *bitmap, const void *image, uint32_t a, uint32_t b)
{
    (void)a, (void)b;
    *(const void **)bitmap = image;
}

struct MediaItem *MediaItem_InitFromRecord(struct MediaItem *item, void *record,
                                           uint8_t flags)
{
    (void)record, (void)flags;
    *(uint32_t *)item = 0;
    return item;
}

/* The library's main list and the list on screen. A song's cover is base + row. */
static uint32_t main_list = 500, own_list = 700;

void *LibraryModelRef_Get(void *ref)
{
    assert(ref == selection + MediaListSelection_model);
    return &own_list;
}

void rv_media_model_item(void *model, int32_t row, struct rv_media_item *item)
{
    *(uint32_t *)rv_media_item(item) = *(uint32_t *)model + (uint32_t)row;
}

void *Genius_GetInstance(void)
{
    return bank;
}

void Genius_GetItem(void *genius, uint32_t row, void *item)
{
    (void)genius;
    *(uint32_t *)item = 100 + row;
}

int MediaItem_IsValid(struct MediaItem *item)
{
    return *(uint32_t *)item != 0;
}

uint32_t MediaItem_HasArtwork(struct MediaItem *item)
{
    (void)item;
    return (uint32_t)has_art;
}

uint64_t MediaItem_GetDbid(struct MediaItem *item)
{
    return *(uint32_t *)item;
}

uint32_t MediaItem_GetArtworkId(struct MediaItem *item)
{
    return *(uint32_t *)item;
}

void MediaItem_Destroy(struct MediaItem *item)
{
    (void)item;
}

uint32_t(rv_hook_next)(const void *next, uintptr_t a, uintptr_t b, uintptr_t c,
                       uintptr_t d, uintptr_t e, uintptr_t f)
{
    (void)b, (void)f;
    property_category = selection[MediaListSelection_category];
    property_all_row = selection[MediaListSelection_all_row];
    property_enabled = selection[MediaListSelection_row_artwork_enabled];
    property_model = RV_FIELD(selection, MediaListSelection_model, void *);
    if (next == song_count)
        return *RV_FIELD(a, SongArtworkProvider_model, uint32_t *);
    if (next == song_cover)
        return *RV_FIELD(a, SongArtworkProvider_model, uint32_t *) + (uint32_t)b;
    if (next == row_property && c == Property_NestedPlaylistRow)
        *(uint32_t *)e = answer;
    if (next == list_property)
        *(const uint32_t **)d = answer_set;
    return a ? 1 : 0;
}

static uintptr_t me(void)
{
    return (uintptr_t)selection;
}

/* Apple's own list sets the category and then asks for its cover source. */
static void open_list(int category)
{
    selection[MediaListSelection_category] = (uint8_t)category;
    select_source(me(), (uint32_t)category, select_source);
}

static void draw_row(uint32_t row)
{
    uintptr_t out = 0;
    row_property(me(), Property_Drawable, Property_RowArtwork, row, row_property,
                 (uintptr_t)&out);
}

static void draw_cover(void)
{
    draw_row(0);
}

static void rows(void)
{
    static uint32_t list[ResourceBlockList_id / 4 + 1];
    static uint32_t song[MenuRow_bytes / 4], refresh[MenuRow_bytes / 4],
        other[MenuRow_bytes / 4];

    enum { SONG = 1, REFRESH, OTHER };

    put(0, SONG, Property_SongTitle);
    put(1, REFRESH, 0);
    put(2, OTHER, Property_ArtistName);
    RV_FIELD(list, ResourceBlockList_type, uint32_t) = Resource_ITEM;
    RV_FIELD(song, MenuRow_style, uint32_t) = MenuRowStyle_TwoLine;
    RV_FIELD(song, MenuRow_title, uint32_t) = SONG;
    RV_FIELD(other, MenuRow_style, uint32_t) = MenuRowStyle_TwoLine;
    RV_FIELD(other, MenuRow_title, uint32_t) = OTHER;
    RV_FIELD(refresh, MenuRow_style, uint32_t) = MenuRowStyle_Text;
    RV_FIELD(refresh, MenuRow_title, uint32_t) = REFRESH;
    RV_FIELD(refresh, MenuRow_id, uint32_t) = RES_MediaLists_Genius_Refresh_Item;
    uint32_t stock_song[MenuRow_bytes / 4], stock_refresh[MenuRow_bytes / 4],
        stock_other[MenuRow_bytes / 4];
    memcpy(stock_song, song, sizeof song);
    memcpy(stock_refresh, refresh, sizeof refresh);
    memcpy(stock_other, other, sizeof other);

    for (int i = 0; i < 3; i++) { /* every opening of the screen */
        append_row((uintptr_t)list, (uintptr_t)song, MenuRow_bytes, 0, append_row);
        append_row((uintptr_t)list, (uintptr_t)refresh, MenuRow_bytes, 0, append_row);
        append_row((uintptr_t)list, (uintptr_t)other, MenuRow_bytes, 0, append_row);
    }
    assert(RV_FIELD(song, MenuRow_style, uint32_t) == MenuRowStyle_Artwork);
    assert(RV_FIELD(refresh, MenuRow_style, uint32_t) == MenuRowStyle_IconTitle);
    assert(RV_FIELD(refresh, MenuRow_title_from_model, uint32_t) == 1);
    assert(!memcmp(other, stock_other, sizeof other) && !find(OTHER)->changed);
    assert(find(SONG)->words[0] == 2 && find(REFRESH)->words[0] == 3);

    unload();
    assert(!memcmp(song, stock_song, sizeof song));
    assert(!memcmp(refresh, stock_refresh, sizeof refresh));
}

static void session(void)
{
    /* No cover is loaded before a list asks for one. */
    open_list(MediaListCategory_Songs);
    assert(!active());
    draw_cover();
    draw_cover();
    assert(active() && starts == 1 && selects == 1);
    assert(selected_source == MediaListCategory_MusicVideos);
    assert(property_category == MediaListCategory_Albums);
    assert(selection[MediaListSelection_category] == MediaListCategory_Songs);

    /* The list keeps its covers until the slide has ended. Now Playing covers two
     * screens. */
    leave_screen(1, leave_screen);
    leave_screen(1, leave_screen);
    assert(active());
    open_list(MediaListCategory_Artists);
    draw_cover();
    assert(selects == 1);
    assert(property_category == MediaListCategory_Albums);
    end_transition(1, 0, 0, 0, end_transition);
    assert(!active() && stops == 1);
    end_transition(1, 0, 0, 0, end_transition);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
    assert(stops == 1);

    /* A slide that ends on the list leaves it alone. */
    open_list(MediaListCategory_NestedPlaylists);
    draw_cover();
    end_transition(1, 0, 0, 0, end_transition);
    assert(active());

    /* Another list of songs starts over: both read the same source. */
    leave_screen(1, leave_screen);
    open_list(MediaListCategory_Songs);
    assert(!active());
    draw_cover();
    end_transition(1, 0, 0, 0, end_transition);
    assert(active() && starts == 3 && stops == 2);

    /* Apple's Albums takes the session over and stops it. */
    leave_screen(1, leave_screen);
    open_list(MediaListCategory_Albums);
    end_transition(1, 0, 0, 0, end_transition);
    assert(active() && stops == 2);
    MediaListSelection_StopArtwork(selection);

    /* A session of Apple's is used and left running. */
    MediaListSelection_StartArtwork(selection);
    open_list(MediaListCategory_Songs);
    draw_cover();
    draw_row(300);
    draw_row(300);
    assert(middle == 300);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
    assert(active());
    MediaListSelection_StopArtwork(selection);

    /* Lists without songs never start one. */
    open_list(MediaListCategory_Artists);
    draw_cover();
    assert(!active() && property_category == MediaListCategory_Artists);
}

static void layouts(void)
{
    static const uint32_t stock[] = {MenuRowStyle_Submenu, MenuRowStyle_TwoLine, 0};
    const uint32_t *set = NULL;
    uint32_t style = 0;

    answer = MenuRowStyle_TwoLine;
    row_property(me(), Property_Layout, Property_NestedPlaylistRow, 0, row_property,
                 (uintptr_t)&style);
    assert(style == MenuRowStyle_Artwork);
    answer = MenuRowStyle_Submenu;
    row_property(me(), Property_Layout, Property_NestedPlaylistRow, 0, row_property,
                 (uintptr_t)&style);
    assert(style == MenuRowStyle_Submenu);

    answer_set = stock;
    list_property(me(), Property_LayoutSet, Property_NestedPlaylistRow, (uintptr_t)&set,
                  list_property);
    assert(set[0] == MenuRowStyle_Submenu && set[1] == MenuRowStyle_Artwork && !set[2]);
}

static void covers(void)
{
    uint32_t provider[SongArtworkProvider_bytes / 4] = {0};
    uintptr_t p = (uintptr_t)provider;
    RV_FIELD(p, SongArtworkProvider_model, uint32_t *) = &main_list;

    genius_songs = 3;
    selection[MediaListSelection_category] = MediaListCategory_Genius;
    assert(song_count(p, song_count) == 3);
    assert(song_cover(p, 2, song_cover) == 102);
    assert(!song_cover(p, 3, song_cover));
    has_art = 0;
    assert(!song_cover(p, 2, song_cover));
    has_art = 1;

    /* A list of songs is read from its own model, Apple's music videos are not. */
    selection[MediaListSelection_category] = MediaListCategory_Songs;
    assert(song_count(p, song_count) == 700);
    assert(song_cover(p, 2, song_cover) == 702);
    selection[MediaListSelection_category] = MediaListCategory_MusicVideos;
    assert(song_count(p, song_count) == 500);
    assert(song_cover(p, 2, song_cover) == 502);
    assert(RV_FIELD(p, SongArtworkProvider_model, uint32_t *) == &main_list);
}

/* The session starts over once when the songs move to other rows. */
static void moved_songs(void)
{
    open_list(MediaListCategory_NestedPlaylists);
    draw_cover();
    int before = selects;
    draw_cover();
    assert(selects == before);
    own_list++;
    draw_cover();
    draw_cover();
    assert(selects == before + 1);

    /* The row above the songs is not one of them. */
    selection[MediaListSelection_all_row] = 1;
    own_list++;
    draw_cover();
    assert(selects == before + 1);
    draw_row(1);
    assert(selects == before + 2);
    selection[MediaListSelection_all_row] = 0;

    /* A list that leaves keeps its covers. */
    leave_screen(1, leave_screen);
    own_list++;
    draw_cover();
    assert(selects == before + 2);
    end_transition(1, 0, 0, 0, end_transition);
    assert(!active());
}

/* The session follows the rows on screen, in a long list and in its next opening. */
static void scrolling(void)
{
    open_list(MediaListCategory_Songs);
    draw_row(600);
    draw_row(601);
    assert(middle == 601);
    int before = moves;
    draw_row(608);
    draw_row(594);
    assert(moves == before);
    for (uint32_t row = 602; row < 1200; row++) {
        draw_row(row);
        assert(middle >= (int)row - ROWS && middle <= (int)row);
    }

    /* Another song in one row starts the session over, around that row. */
    own_list++;
    middle = 0;
    draw_row(1199);
    assert(middle == 1199);

    /* Every drawing of the list asks for its first row too. */
    before = moves;
    draw_row(0);
    draw_row(1199);
    assert(moves == before);
    draw_row(3);
    assert(moves == before);
    draw_row(4);
    assert(middle == 4);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
    open_list(MediaListCategory_Songs);
    draw_row(40);
    draw_row(41);
    assert(middle == 41);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);

    /* A list that opens can ask for a row further down before its first ones. */
    open_list(MediaListCategory_Songs);
    draw_row(8);
    draw_row(1);
    assert(middle == 1);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
}

/* The field at its 32-bit offset is aligned for a pointer of the host. */
static _Alignas(void *) uint8_t memory[Navigator_top_controller + 2 * sizeof(void *)];
static uint8_t *const navigator =
    memory + (-(unsigned)Navigator_top_controller & (sizeof(void *) - 1));

void *Navigator_Get(void)
{
    return navigator;
}

static void set_top(void *controller)
{
    RV_FIELD(navigator, Navigator_top_controller, void *) = controller;
}

static uint32_t guest_songs = 900;

static uint32_t count_guest(void)
{
    return 5;
}

static void guest_song(uint32_t row, void *item)
{
    *(uint32_t *)item = guest_songs + row;
}

/* Up Next of Playback Queue: a list of another extension. */
static void another_extension(void)
{
    static const struct song_covers_list list = {count_guest, guest_song};
    static int queue, other;
    uint32_t provider[SongArtworkProvider_bytes / 4] = {0};
    uintptr_t p = (uintptr_t)provider;
    const struct song_covers_service *covers = extension.service;

    /* Apple's list object can be without a model and keeps the row above its songs. */
    open_list(MediaListCategory_Artists);
    selection[MediaListSelection_all_row] = 1;
    int before = starts;
    set_top(&queue);
    covers->show(&list, NULL);
    draw_row(2);
    assert(!active());
    covers->show(&list, &queue);
    selection[MediaListSelection_row_artwork_enabled] = 0; /* as over Search */
    draw_row(2);
    draw_row(2);
    assert(active() && starts == before + 1 && middle == 2);
    assert(property_category == MediaListCategory_Albums && !property_all_row &&
           property_model && property_enabled);
    assert(!selection[MediaListSelection_row_artwork_enabled]);
    assert(selection[MediaListSelection_all_row] == 1 &&
           !RV_FIELD(selection, MediaListSelection_model, void *));
    assert(song_count(p, song_count) == 5 && song_cover(p, 3, song_cover) == 903);

    /* Every drawing shows the list again. The songs move when the next one plays. */
    before = selects;
    covers->show(&list, &queue);
    draw_row(2);
    assert(selects == before);
    guest_songs++;
    draw_row(2);
    assert(selects == before + 1);

    /* Now Playing covers it. The covers stay until the slide has ended. */
    leave_screen(1, leave_screen);
    set_top(&other);
    covers->show(&list, &queue);
    draw_row(2);
    assert(active());
    end_transition(1, 0, 0, 0, end_transition);
    assert(!active());

    /* A menu opens and closes over Now Playing. A redraw out of view starts nothing. */
    leave_screen(1, leave_screen);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
    covers->show(&list, &queue);
    draw_row(2);
    assert(!active());

    /* Now Playing closes. */
    leave_screen(1, leave_screen);
    set_top(&queue);
    draw_row(2);
    end_transition(1, 0, 0, 0, end_transition);
    assert(active());

    /* Menu in the middle of the slide to Now Playing. */
    leave_screen(1, leave_screen);
    set_top(&other);
    leave_screen(1, leave_screen);
    set_top(&queue);
    end_transition(1, 0, 0, 0, end_transition);
    draw_row(2);
    end_transition(1, 0, 0, 0, end_transition);
    assert(active());

    /* A list of Apple's takes over. The other one can still redraw. */
    leave_screen(1, leave_screen);
    set_top(&other);
    open_list(MediaListCategory_Songs);
    covers->show(&list, &queue);
    selection[MediaListSelection_all_row] = 0;
    draw_row(1);
    assert(active() && song_count(p, song_count) != 5);
    end_transition(1, 0, 0, 0, end_transition);
    leave_screen(1, leave_screen);
    end_transition(1, 0, 0, 0, end_transition);
    assert(!active());
}

int main(void)
{
    assert(rv_module_entry(NULL) == &extension);
    rows();
    session();
    layouts();
    covers();
    moved_songs();
    scrolling();
    another_extension();
    return 0;
}
