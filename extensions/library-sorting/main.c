/* SPDX-License-Identifier: GPL-3.0-only */

/* Library Sorting: Settings > Sorting chooses the order of Cover Flow, the
 * Albums list and an artist's albums. The album builders' calls sort a
 * browser's rows once Apple has built them (sort.c); Cover Flow's rows are
 * final only when its merged build returns, so its call sorts them there.
 * The quick scroll overlay shows and steps by the years (overlay.c). */

#include "shared.h"
#include "sort.h"
#include "overlay.h"
#include "../album-artists/service.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

const struct rv_api *api;
rv_extension_handle self;

enum { KEY_COVER_FLOW = 1, KEY_ALBUMS, KEY_ARTIST_ALBUMS };

enum { COVER_FLOW_ARTIST = 0 }; /* the Artist label's index in cover_flow_labels */

enum { ALBUMS_ARTIST = 1 }; /* the Artist label's index in albums_labels */

static const char *const cover_flow_labels[] = {"Artist", "Name", "Year", "Newest",
                                                "Last Added"};
static const char *const albums_labels[] = {"Name", "Artist", "Year", "Newest",
                                            "Last Added"};
static const char *const artist_albums_labels[] = {"Name", "Year", "Newest",
                                                   "Last Added"};

/* The panes' description of each order, one per label. */
static const char *const cover_flow_captions[] = {
    "Albums A to Z by Artist", "Albums A to Z", "Oldest Albums First",
    "Newest Albums First", "Last Added Albums First"};
static const char *const albums_captions[] = {
    "Albums A to Z", "Albums A to Z by Artist", "Oldest Albums First",
    "Newest Albums First", "Last Added Albums First"};
static const char *const artist_albums_captions[] = {
    "Albums A to Z", "Oldest Albums First", "Newest Albums First",
    "Last Added Albums First"};
_Static_assert(RV_COUNT(cover_flow_captions) == RV_COUNT(cover_flow_labels),
               "captions");
_Static_assert(RV_COUNT(albums_captions) == RV_COUNT(albums_labels), "captions");
_Static_assert(RV_COUNT(artist_albums_captions) == RV_COUNT(artist_albums_labels),
               "captions");

static int album_artists_running(void)
{
    return api->extension_service(ALBUM_ARTISTS_ID) != NULL;
}

/* The Artist choices of Cover Flow and Albums read Album Artist while Album
 * Artists runs, when the albums sort by it. */
static const char *artist_text(uint32_t value, uint32_t artist_value, int caption)
{
    if (value != artist_value || !album_artists_running())
        return NULL;
    return caption ? "Albums A to Z by Album Artist" : "Album Artist";
}

static const char *cover_flow_label(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return artist_text(value, COVER_FLOW_ARTIST, 0);
}

static const char *cover_flow_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return artist_text(value, COVER_FLOW_ARTIST, 1);
}

static const char *albums_label(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return artist_text(value, ALBUMS_ARTIST, 0);
}

static const char *albums_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    return artist_text(value, ALBUMS_ARTIST, 1);
}

static const struct rv_setting settings[] = {
    RV_SETTING_CHOICE(KEY_COVER_FLOW, "Cover Flow", 0, cover_flow_labels,
                      .captions = cover_flow_captions, .label_text = cover_flow_label,
                      .caption_text = cover_flow_caption),
    RV_SETTING_CHOICE(KEY_ALBUMS, "Albums", 0, albums_labels,
                      .captions = albums_captions, .label_text = albums_label,
                      .caption_text = albums_caption),
    RV_SETTING_CHOICE(KEY_ARTIST_ALBUMS, "Artist's Albums", 0, artist_albums_labels,
                      .captions = artist_albums_captions),
};

static int in_cover_flow;            /* Cover Flow's merged build is running */
static void *built[REGISTRY_SLOTS];  /* by registry slot, the browsers built here */
static void *flow_sorted;            /* the browser whose rows Cover Flow's sort left */
static enum order flow_sorted_order; /* the order it left them in */

static void remember(void *browser)
{
    unsigned slot = registry_slot(browser);
    if (slot < REGISTRY_SLOTS)
        built[slot] = browser;
}

/* A browser of built[] still in its registry slot: one Apple freed without
 * LibraryBrowser_Destroy is gone from it. */
static void *built_browser(unsigned slot)
{
    return built[slot] && ((void **)BrowserRegistry)[slot] == built[slot] ? built[slot]
                                                                          : NULL;
}

/* The rows built here go, to be built again on the next open: the menus
 * reconfigure their lists as they activate. Settings is not under them, so
 * no list of these rows is on screen. */
static void clear_built(void)
{
    for (unsigned i = 0; i < REGISTRY_SLOTS; i++) {
        if (!built[i])
            continue;
        if (built_browser(i))
            MediaBrowser_ClearAlbums(built[i]);
        sort_forget(built[i]);
        built[i] = NULL;
    }
    flow_sorted = NULL;
}

/* A changed order applies from the next build. */
static void setting_changed(uint16_t key)
{
    (void)key;
    clear_built();
}

/* Cover Flow's order, one per label: Artist keeps Apple's, or sorts by Album
 * Artists' Sort As texts while it runs; Name sorts by album name, and the
 * rest as in Albums. */
static enum order cover_flow_order(void)
{
    static const enum order orders[] = {ORDER_STOCK, ORDER_ALBUM, ORDER_YEAR,
                                        ORDER_YEAR_NEWEST, ORDER_ADDED};

    uint32_t value = (uint32_t)api->setting_get_int(self, KEY_COVER_FLOW);
    if (value == COVER_FLOW_ARTIST && album_artists_running())
        return ORDER_ARTIST;
    return orders[value];
}

/* The list a build is for: an artist's albums under an artist filter, set by
 * the Artists screens and a genre's artists, checked first because the
 * Artists screens build in Artist order too; Cover Grid in Artist order
 * without one, as Cover Flow; the rest, a genre's or a composer's albums
 * included, are album lists. */
static enum order order_of(void *browser)
{
    if (RV_FIELD(browser, MediaBrowser_artist_filter, uint16_t)) {
        static const enum order artist[] = {ORDER_STOCK, ORDER_YEAR, ORDER_YEAR_NEWEST,
                                            ORDER_ADDED};

        return artist[api->setting_get_int(self, KEY_ARTIST_ALBUMS)];
    }
    if (RV_FIELD(browser, MediaBrowser_order_selector, uint8_t) ==
        MediaOrderSelector_Artist)
        return cover_flow_order();

    static const enum order albums[] = {ORDER_STOCK, ORDER_ARTIST, ORDER_YEAR,
                                        ORDER_YEAR_NEWEST, ORDER_ADDED};

    return albums[api->setting_get_int(self, KEY_ALBUMS)];
}

/* MediaBrowser_BuildGroupedValues as MediaBrowser_BuildAlbums and
 * MediaBrowser_BuildCompilationAlbums call it: a real build sets the album
 * tokens, a cached one returns with them set. */
static uint32_t build(uint32_t browser, uint32_t unused, uint32_t field_low,
                      uint32_t field_high, const void *next, uint32_t callback)
{
    void *b = ptr(browser);
    int cached = RV_FIELD(b, MediaBrowser_album_tokens, void *) != NULL;
    uint32_t result =
        api->hook_next(next, browser, unused, field_low, field_high, callback, 0);
    if (!result && !cached && !in_cover_flow &&
        RV_FIELD(b, MediaBrowser_album_tokens, void *)) {
        remember(b);
        if (b == flow_sorted)
            flow_sorted = NULL;
        sort_albums(b, order_of(b));
    }
    return result;
}

/* Cover Flow's model asks for its rows each time it opens; the merged build
 * keeps rows already in place, such as another list's, so they are sorted
 * unless Cover Flow's sort left them in its order. */
static uint32_t build_cover_flow(uint32_t browser, const void *next)
{
    void *b = ptr(browser);
    int kept = RV_FIELD(b, MediaBrowser_albums, void *) !=
               RV_FIELD(b, MediaBrowser_albums_end, void *);
    in_cover_flow = 1;
    uint32_t result = api->hook_next(next, browser, 0, 0, 0, 0, 0);
    in_cover_flow = 0;
    enum order order = cover_flow_order();
    if (!kept || b != flow_sorted || order != flow_sorted_order) {
        remember(b);
        sort_albums(b, order);
        flow_sorted = b;
        flow_sorted_order = order;
    }
    return result;
}

/* LibraryBrowser_Destroy destroys the browser only for a child model. */
static uint32_t destroy_model(uint32_t model, const void *next)
{
    void *browser = RV_FIELD(ptr(model), LibraryBrowser_browser, void *);
    if (browser && RV_FIELD(ptr(model), LibraryBrowser_ownership, uint8_t) ==
                       LibraryBrowserOwnership_Child) {
        for (unsigned i = 0; i < REGISTRY_SLOTS; i++)
            if (built[i] == browser)
                built[i] = NULL;
        if (flow_sorted == browser)
            flow_sorted = NULL;
        sort_forget(browser);
    }
    return api->hook_next(next, model, 0, 0, 0, 0, 0);
}

/* The lists go back to Apple's order. */
static void unload(void)
{
    overlay_unload();
    clear_built();
    sort_forget(NULL);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_MediaBrowser_BuildGroupedValues_Albums_call, build),
    RV_HOOK_FILTER(RV_SITE_MediaBrowser_BuildGroupedValues_Compilations_call, build),
    RV_HOOK_FILTER(RV_SITE_CoverFlowModel_SelectAlbum_BuildMergedAlbums_call,
                   build_cover_flow),
    RV_HOOK_FILTER(RV_SITE_MediaBrowser_ReadAlbumJumpLabel_entry, read_jump_label),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_Update_ClassifyLabel_call, classify_label),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_Update_ShowDigitsImage_call,
                   show_digits_image),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_StepGroup_ClassifyStart_call, classify_step),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_StepGroup_ClassifyBack_call, classify_step),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_StepGroup_ClassifyBackKey_call,
                   classify_step),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_StepGroup_ClassifyProbe_call, classify_step),
    RV_HOOK_FILTER(RV_SITE_QuickScrollList_StepGroup_ClassifyWalk_call, classify_step),
    RV_HOOK_FILTER(RV_SITE_QuickScrollModel_AddGlyphs_slot, add_glyphs),
    RV_HOOK_FILTER(RV_SITE_QuickScrollModel_AddGlyphs_Derived_slot, add_glyphs),
    RV_HOOK_FILTER(RV_SITE_LibraryBrowser_Destroy_entry, destroy_model),
};

/* The Sorting menu: each row's pane describes its order. */
static const struct rv_row rows[] = {
    RV_ROW_SETTING("Cover Flow", KEY_COVER_FLOW, .id = "cover-flow"),
    RV_ROW_SETTING("Albums", KEY_ALBUMS, .id = "albums"),
    RV_ROW_SETTING("Artist's Albums", KEY_ARTIST_ALBUMS, .id = "artist-albums"),
};
static const struct rv_pane panes[] = {
    {.caption_setting = KEY_COVER_FLOW, .bitmap = RV_BITMAP("settings-sorting")},
    {.caption_setting = KEY_ALBUMS, .bitmap = RV_BITMAP("settings-sorting")},
    {.caption_setting = KEY_ARTIST_ALBUMS, .bitmap = RV_BITMAP("settings-sorting")},
};

/* The Sorting list, and the choice screens the rows open, declared for their
 * pane icons; the screens the core makes from the settings have none. */
static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("sorting", "Sorting", rows, panes),
    RV_SCREEN_CHOICE("cover-flow", "Cover Flow", KEY_COVER_FLOW, cover_flow_labels,
                     .bitmap = RV_BITMAP("settings-sorting")),
    RV_SCREEN_CHOICE("albums", "Albums", KEY_ALBUMS, albums_labels,
                     .bitmap = RV_BITMAP("settings-sorting")),
    RV_SCREEN_CHOICE("artist-albums", "Artist's Albums", KEY_ARTIST_ALBUMS,
                     artist_albums_labels, .bitmap = RV_BITMAP("settings-sorting")),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_MUSIC_MENU,
                  RV_ROW_PUSH("Sorting", "sorting"),
                  .pane = RV_PANE(.caption = "Set the Order of Your Library",
                                  .bitmap = RV_BITMAP("settings-sorting"))),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .unload = unload,
    RV_SETTINGS(settings),
    .setting_changed = setting_changed,
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(const struct rv_api *core,
                                            rv_extension_handle handle)
{
    api = core;
    self = handle;
    return &extension;
}
