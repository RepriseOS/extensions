/* SPDX-License-Identifier: GPL-3.0-only */

/* Packages and PodBox Arcade carts under /Reprise/Games/ and /Reprise/Apps/ in
 * Apple's Games list; carts.c lists the carts, arcade.c starts them. The
 * games service builds its one list once, so the build entry clears it whenever
 * what it holds is not what is wanted (games, or apps while the Apps screen is
 * open) and Apple scans again before a screen draws it; Apps scans before its
 * screen is pushed. Opening Apps sets a built games list aside instead and
 * closing it puts the list back, so Games is not scanned again for a visit to
 * Apps. The manifest reader is handed no signature path for a package, which is
 * how Apple itself reads a manifest it does not verify.
 *
 * Adapted from the core's payload/homebrew.c (fd5d367) by lgreitis. */

#include <stddef.h>

#include "arcade.h"
#include "carts.h"
#include "eapp_reprise_abi.h"
#include "osos-2.0.5.h"
#include "packages.h"
#include "rv_api.h"
#include "rv_debug.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"

#define PATH_BYTES 258 /* the text of Apple's legacy path, as the core's file layer */

static rv_extension_handle self;

/* A root as the games service scans it, as the manifest's content folder, and
 * where the packages under it keep their data: one folder under `data` for each
 * of Apple's UserData, Stats and SharedData, named as on Apple's disk for games
 * and with app in place of game for apps. */
struct root {
    const char *path;
    const char *content;
    const char *data;
    const char *user_data, *stats, *shared_data;
    const char *icons; /* of its carts, a folder of this extension's cache */
};
static const struct root games_root = {"/Reprise/Games/", "Games", "/Reprise/Data/Games/",
                                       "gamedata_RW/", "gamestats_WO/", "gamedata_ShareRW/",
                                       "icons/games"};
static const struct root apps_root = {"/Reprise/Apps/", "Apps", "/Reprise/Data/Apps/",
                                      "appdata_RW/", "appstats_WO/", "appdata_ShareRW/",
                                      "icons/apps"};

/* The root the last scan listed, its package ids, NUL separated, ending in an
 * empty name, and its carts; what GameFiles_BuildPath redirects. */
static const struct root *listed_root;
static char *listed_ids;
static struct carts *listed_carts;
static struct packages *listed_packages;

/* What the list is wanted as, and what it holds: games, or apps while the Apps
 * screen is open. A list built before the extension loaded is dropped at the
 * first build after, so it is scanned again with the hooks in place. */
enum listing { GAMES, APPS };
static enum listing wanted, built;
static int fresh = 1;
/* The games service, from its first list build through the hooks; NULL until then. */
static void *service;
/* The games list set aside while the Apps screen is open: the words of Apple's
 * list that hold its entries, its ids and its carts. Every reader of the list indexes it
 * afresh, so exchanging these words swaps the whole list. */
static const uint32_t list_words[] = {GameList_count, GameList_storage, GameList_capacity};
static uint32_t kept_words[RV_COUNT(list_words)];
static char *kept_ids;
static struct carts *kept_carts;
static struct packages *kept_packages;
static int kept;
/* The apps scans since the games list was kept. */
static unsigned apps_scans;
/* The packages and carts under /Reprise/Apps/, counted again whenever a list build reads
 * the disk anyway, so the Extras pane does not; -1 until first counted. */
static int apps_count = -1;

/* 1 for the `n` bytes of a folder name that is one package id: not empty, not
 * starting with a dot, no path or drive separator. */
static int is_package_id(const char *name, unsigned n)
{
    if (!n || name[0] == '.')
        return 0;
    for (unsigned i = 0; i < n; i++)
        if (name[i] == '/' || name[i] == '\\' || name[i] == ':')
            return 0;
    return 1;
}

/* The id in root + id + "/Manifest.plist" under one of the roots, its length in
 * `*bytes`; NULL for another path. */
static const char *manifest_id(const char *path, unsigned *bytes)
{
    const struct root *const roots[] = {&games_root, &apps_root};

    if (!path)
        return NULL;
    for (unsigned r = 0; r < RV_COUNT(roots); r++) {
        unsigned n = strlen(roots[r]->path);
        if (memcmp(path, roots[r]->path, n) != 0)
            continue;
        const char *id = path + n, *end = id;
        while (*end && *end != '/')
            end++;
        *bytes = end - id;
        return is_package_id(id, end - id) && strcmp(end, "/Manifest.plist") == 0 ? id : NULL;
    }
    return NULL;
}

static uint32_t on_manifest_reader(void *reader, const char *manifest, uint32_t volume,
                                   const char *signature, const void *next)
{
    unsigned bytes;
    if (volume == FileVolume_Disk && manifest_id(manifest, &bytes))
        signature = 0;
    return rv_hook_next(next, (uint32_t)reader, (uint32_t)manifest, volume,
                        (uint32_t)signature, 0, 0);
}

/* A cart has no manifest file: Apple gets the engine's instead. */
static uint32_t on_read_manifest(const uint32_t *reader, void *out_manifest, const void *next)
{
    const char *path = (const char *)RV_FIELD(reader, GameManifestReader_manifest_path, uint32_t);
    char id[PACKAGE_ID_BYTES];
    unsigned bytes;
    const char *name = manifest_id(path, &bytes);
    if (name && bytes < sizeof id) {
        memcpy(id, name, bytes);
        id[bytes] = 0;
        if (carts_file(listed_carts, id))
            return arcade_read_manifest(self, id, out_manifest);
        if (package_is_scanned(id) || packages_has(listed_packages, id))
            return packages_read_manifest(listed_packages, id, out_manifest);
    }
    return rv_hook_next(next, (uint32_t)reader, (uint32_t)out_manifest, 0, 0, 0, 0);
}

_Static_assert(PACKAGE_ID_BYTES >= CART_LISTED_ID_BYTES, "a cart's id fits too");

/* A folder that took a package's place lists only its own files. */
static uint32_t on_list_folder(void *list, void *queued, const void *next)
{
    if (packages_have_started(listed_packages))
        return on_folder_list(list, queued, next);
    return rv_hook_next(next, (uint32_t)list, (uint32_t)queued, 0, 0, 0, 0);
}

#if __has_include("eapp_profile_abi.h") && defined(RV_HAS_GAME_PROBE)
#include "eapp_profile_abi.h"

static int game_profile(const char *name, uint32_t units, uint32_t function,
                        uint32_t offset, int32_t native)
{
    rv_game_probe volatile *slot = RV_OPTIONAL(rv_debug_game_slot, NULL);
    rv_game_probe probe = slot ? *slot : NULL;
    return probe && probe(name, units, function, offset, native);
}
#endif

/* An eApp built with REPRISE_ONLY finds the calls of eapp_reprise.h here. */
static const struct eapp_reprise_host reprise_calls = {.version = EAPP_REPRISE_VERSION};

static void offer_reprise_calls(uint8_t *image, uint32_t bytes, int homebrew)
{
    struct eapp_reprise_block *block =
        (struct eapp_reprise_block *)(image + GameImageHeader_bytes);
    if (bytes >= GameImageHeader_bytes + sizeof *block &&
        memcmp(block->text, EAPP_REPRISE_TEXT, sizeof EAPP_REPRISE_TEXT) == 0) {
        block->host = (uint32_t)&reprise_calls;
        bytes -= sizeof *block;
        image += sizeof *block;
    }
#ifdef EAPP_PROFILE_ABI_H
    if (homebrew &&
        bytes >= GameImageHeader_bytes + sizeof(struct eapp_profile_block)) {
        struct eapp_profile_block *profile = (void *)(image + GameImageHeader_bytes);
        if (!memcmp(profile->tag, EAPP_PROFILE_TAG, sizeof profile->tag) &&
            !profile->report)
            profile->report = game_profile;
    }
#else
    (void)homebrew;
#endif
}

/* The program of a cart is the engine. */
static uint32_t on_read_program(void *loader, const char *id, uint32_t capacity,
                                void *buffer, const void *next, uint32_t *out_bytes)
{
#ifdef EAPP_PROFILE_ABI_H
    game_profile("", 0, UINT32_MAX, 0, -1);
#endif
    if (carts_file(listed_carts, id)) {
        uint32_t loaded = arcade_read_program(self, buffer, capacity, out_bytes);
        if (loaded)
            offer_reprise_calls(buffer, *out_bytes, 1);
        return loaded;
    }
    int package = packages_has(listed_packages, id);
    const uint32_t read =
        package ? (uint32_t)packages_read_program(id, buffer, capacity, out_bytes)
                : rv_hook_next(next, (uint32_t)loader, (uint32_t)id, capacity,
                               (uint32_t)buffer, (uint32_t)out_bytes, 0);
    if (read)
        offer_reprise_calls(buffer, *out_bytes, package);
    return read;
}

struct folders {
    uint32_t bytes;
    char *out;
};

static void count_folder(const char *name, int is_folder, void *arg)
{
    struct folders *f = arg;
    if (is_folder && is_package_id(name, strlen(name))) {
        f->bytes += strlen(name) + 1;
    }
}

static void copy_folder(const char *name, int is_folder, void *arg)
{
    struct folders *f = arg;
    if (!is_folder || !is_package_id(name, strlen(name)))
        return;
    unsigned n = strlen(name) + 1;
    memcpy(f->out, name, n);
    f->out += n;
}

struct app_folders {
    const struct packages *packages;
    int count;
};

/* The folder beside a package holds the user's files for it. */
static void count_app(const char *name, int is_folder, void *arg)
{
    struct app_folders *f = arg;
    if (is_folder && is_package_id(name, strlen(name)) &&
        !packages_own_folder(f->packages, name))
        f->count++;
}

/* A pane that showed another count of /Reprise/Apps/ reads it again. */
static void set_apps_count(int count)
{
    int shown = apps_count;
    apps_count = count;
    if (shown >= 0 && count != shown)
        rv_ui_refresh(self, NULL);
}

static void count_listed_apps(const struct carts *carts, const struct packages *packages)
{
    struct app_folders f = {packages, 0};
    rv_content_list(self, apps_root.content, count_app, &f);
    set_apps_count(f.count + (int)carts_count(carts) + (int)packages_count(packages));
}

static void count_apps(void)
{
    struct carts *carts = carts_scan(self, NULL, apps_root.content, apps_root.icons);
    struct packages *packages = packages_scan(NULL, apps_root.content);
    count_listed_apps(carts, packages);
    if (carts)
        rv_free(self, carts);
    if (packages)
        rv_free(self, packages);
}

static void forget_listed(void)
{
    if (listed_ids)
        rv_free(self, listed_ids);
    if (listed_carts)
        rv_free(self, listed_carts);
    struct packages *packages = listed_packages;
    listed_ids = NULL;
    listed_carts = NULL;
    listed_packages = NULL; /* before it is freed: on_artwork_file reads it */
    if (packages)
        rv_free(self, packages);
}

/* Remembers the ids under `root`, lets Apple scan it and adds the carts.
 * Without memory for the ids the root is not scanned, but the list still
 * counts as built from it. */
static void scan_root(void *games, void *list, const struct root *root)
{
    struct folders f = {1, NULL};
    rv_content_list(self, root->content, count_folder, &f);
    forget_listed();
    listed_ids = rv_alloc(self, f.bytes);
    listed_root = root;
    if (listed_ids) {
        f.out = listed_ids;
        rv_content_list(self, root->content, copy_folder, &f);
        *f.out = 0;
        GamesService_ScanRoot(games, list, FileVolume_Disk, root->path);
    }
    listed_carts = carts_scan(self, list, root->content, root->icons);
    listed_packages = packages_scan(list, root->content);
    rv_log_flush(self);
    if (root == &apps_root)
        count_listed_apps(listed_carts, listed_packages);
}

static uint32_t on_build_list(void *games, const void *next)
{
    service = games;
    if (fresh || built != wanted) {
        GamesService_ClearList(games);
        built = wanted;
        fresh = 0;
    }
    return rv_hook_next(next, (uint32_t)games, 0, 0, 0, 0, 0);
}

static uint32_t on_scan_built_in_root(void *games, void *list, uint32_t volume,
                                      const char *root, const void *next)
{
    if (wanted == APPS)
        return 0;
    return rv_hook_next(next, (uint32_t)games, (uint32_t)list, volume, (uint32_t)root, 0, 0);
}

static uint32_t on_scan_disk_root(void *games, void *list, uint32_t volume, const char *root,
                                  const void *next)
{
    if (wanted == APPS) {
        apps_scans++;
        scan_root(games, list, &apps_root);
        return 0;
    }
    uint32_t result =
        rv_hook_next(next, (uint32_t)games, (uint32_t)list, volume, (uint32_t)root, 0, 0);
    scan_root(games, list, &games_root);
    count_apps();
    return result;
}

static int listed(const char *id)
{
    if (carts_file(listed_carts, id) || package_is_scanned(id) ||
        packages_has(listed_packages, id))
        return 1;
    if (!listed_ids)
        return 0;
    for (const char *name = listed_ids; *name; name += strlen(name) + 1)
        if (strcmp(name, id) == 0)
            return 1;
    return 0;
}

/* The folder under the listed root's data folder for UserData, Stats or
 * SharedData. */
static const char *data_folder(uint32_t kind)
{
    switch (kind) {
    case GameDirectory_UserData:
        return listed_root->user_data;
    case GameDirectory_Stats:
        return listed_root->stats;
    default:
        return listed_root->shared_data;
    }
}

/* Appends `text` at `*at`, leaving room for the NUL before `end`; 0 when it
 * does not fit. */
static int append(char **at, char *end, const char *text)
{
    unsigned n = strlen(text);
    if (n >= (unsigned)(end - *at))
        return 0;
    memcpy(*at, text, n);
    *at += n;
    return 1;
}

/* The path of a file in the package of `id`. A cart's package has the cart and
 * its icon; every other name in it leads to a file that does not exist. */
static int package_path(char **at, char *end, const char *id, const char *leaf)
{
    const char *cart = carts_file(listed_carts, id);
    char alias[PACKAGE_ALIAS_BYTES];
    if (packages_has(listed_packages, id) && package_alias(id, leaf, alias))
        return append(at, end, alias);
    if (cart && strcmp(leaf, CART_LEAF) == 0)
        return append(at, end, listed_root->path) && append(at, end, cart);
    if (cart && strcmp(leaf, CART_ICON_LEAF) == 0) {
        char icon[CART_ICON_NAME_BYTES];
        carts_icon(listed_carts, id, icon);
        return append(at, end, CACHE_FOLDER) && append(at, end, listed_root->icons) &&
               append(at, end, "/") && append(at, end, icon);
    }
    return append(at, end, listed_root->path) && append(at, end, id) && append(at, end, "/") &&
           append(at, end, leaf);
}

/* A listed id's package is <root><id>/ and its data <data><folder><id>/, the
 * shared folder without the id as on Apple's disk; Apple's games and a path
 * that does not fit stay Apple's. */
static uint32_t on_build_path(struct NativeString *out, uint32_t kind, struct NativeString *id,
                              uint32_t storage, const void *next, const char *leaf)
{
    const char *name = id ? NativeString_GetUtf8(id) : NULL;
    char path[PATH_BYTES], *at = path, *end = path + sizeof path;
    int fits = 0;
    const char *file = leaf ? leaf : "";
    if (*file == '/')
        file++;
    if (kind <= GameDirectory_SharedData && storage == GameStorage_Disk && name &&
        listed(name)) {
        if (kind == GameDirectory_Package)
            fits = package_path(&at, end, name, file);
        else
            fits = append(&at, end, listed_root->data) &&
                   append(&at, end, data_folder(kind)) &&
                   (kind == GameDirectory_SharedData ||
                    (append(&at, end, name) && append(&at, end, "/"))) &&
                   append(&at, end, file);
    }
    if (fits) {
        *at = 0;
        NativeString_InitUtf8(out, path);
        return 0;
    }
    return rv_hook_next(next, (uint32_t)out, kind, (uint32_t)id, storage, (uint32_t)leaf, 0);
}

/* The caption of a row while the list is apps: Apple's words for the play count
 * with Opened in place of Played, the last still formatted by Apple. */
static uint32_t on_played_string(void *resources, uint32_t id, const void *next)
{
    if (wanted == APPS) {
        if (id == RES_GamesMenu_NeverPlayed_String)
            return (uint32_t)rv_text(self, RV_TEXT(never_opened));
        if (id == RES_GamesMenu_PlayedOnce_String)
            return (uint32_t)rv_text(self, RV_TEXT(opened_once));
        if (id == RES_GamesMenu_PlayedTimes_String)
            return (uint32_t)rv_text(self, RV_TEXT(opened_times));
    }
    return rv_hook_next(next, (uint32_t)resources, id, 0, 0, 0, 0);
}

/* Apple keeps loaded row icons by artwork id, row + 1, across screens, so the
 * rows of the apps list take Apple's id plus APPS_ARTWORK_BASE and Games and
 * Apps never show each other's icons. */
#define APPS_ARTWORK_BASE 0x10000

static uint32_t on_artwork_id(void *games, uint32_t row, uint32_t *out_id, const void *next)
{
    uint32_t found = rv_hook_next(next, (uint32_t)games, row, (uint32_t)out_id, 0, 0, 0);
    if (found && listed_root == &apps_root)
        *out_id += APPS_ARTWORK_BASE;
    return found;
}

/* Apple's artwork id, row + 1, for an artwork id of the list held; 0 for an id
 * of the other list. */
static uint32_t apple_artwork_id(uint32_t id)
{
    if (listed_root != &apps_root)
        return id < APPS_ARTWORK_BASE ? id : 0;
    return id > APPS_ARTWORK_BASE ? id - APPS_ARTWORK_BASE : 0;
}

static uint32_t on_artwork_path(void *games, uint32_t id, void *out, const void *next)
{
    id = apple_artwork_id(id);
    if (!id)
        return 0;
    return rv_hook_next(next, (uint32_t)games, id, (uint32_t)out, 0, 0, 0);
}

/* The icon of a package starts at its place in the package. */
static uint32_t on_artwork_file(void *source, uint32_t id, uint32_t format, void *out_path,
                                const void *next, uint32_t *offset, uint32_t *bytes,
                                uint8_t *flags)
{
    const uint32_t found = rv_hook_next(next, (uint32_t)source, id, format, (uint32_t)out_path,
                                        (uint32_t)offset, (uint32_t)bytes);
    (void)flags;
    return found &&
           packages_icon(listed_packages, NativeString_GetUtf8(out_path), offset, *bytes);
}

static uint32_t on_artwork_storage(void *games, uint32_t id, const void *next)
{
    id = apple_artwork_id(id);
    if (!id)
        return 0;
    return rv_hook_next(next, (uint32_t)games, id, 0, 0, 0, 0);
}

/* Empties Apple's list, which frees its entries, and forgets their ids. */
static void clear_list(void)
{
    GamesService_ClearList(service);
    forget_listed();
}

/* Exchanges the entries of Apple's list with the kept ones, ids included. */
static void swap_list(void)
{
    for (unsigned i = 0; i < RV_COUNT(list_words); i++) {
        uint32_t *word = &RV_FIELD(service, GamesService_list + list_words[i], uint32_t);
        uint32_t held = *word;
        *word = kept_words[i];
        kept_words[i] = held;
    }
    char *ids = listed_ids;
    listed_ids = kept_ids;
    kept_ids = ids;
    struct carts *carts = listed_carts;
    listed_carts = kept_carts;
    kept_carts = carts;
    struct packages *packages = listed_packages;
    listed_packages = kept_packages;
    kept_packages = packages;
}

/* Ends the keeping: Apple's clear frees the entries of the list it holds, the
 * apps, and the games come back; `restore` keeps them as built, otherwise they
 * are freed too and Games is scanned again. */
static void end_keeping(int restore)
{
    clear_list();
    swap_list();
    memset(kept_words, 0, sizeof kept_words);
    listed_root = &games_root;
    kept = 0;
    if (restore) {
        RV_FIELD(service, GamesService_list_built, uint32_t) = 1;
        built = GAMES;
        return;
    }
    clear_list();
}

/* Back to games once the Apps screen closed: the kept games list returns when
 * the apps were scanned once and are still listed. Anything else means Apple
 * cleared the list, as it does when disk mode ends; the kept list is out of date
 * then and goes. */
static void apps_closed(const struct rv_context *ctx)
{
    (void)ctx;
    wanted = GAMES;
    if (kept)
        end_keeping(apps_scans == 1 && RV_FIELD(service, GamesService_list_built, uint32_t));
}

/* The Apps row: the list is wanted as apps from before the push until the
 * screen closes. A games list built through the hooks is set aside for an empty
 * one (the kept words start zero), so Games is not scanned again after Apps.
 * The apps are scanned before the push: the screen starts Apple's artwork
 * session as it activates, before its first count, and the session loads the
 * icons of as many rows as the list holds then. */
static void open_apps(const struct rv_context *ctx)
{
    if (service && !fresh && built == GAMES &&
        RV_FIELD(service, GamesService_list_built, uint32_t)) {
        swap_list();
        listed_root = &apps_root;
        RV_FIELD(service, GamesService_list_built, uint32_t) = 0;
        built = APPS;
        apps_scans = 0;
        kept = 1;
    }
    wanted = APPS;
    GamesService_BuildList(GamesService_Get());
    if (rv_ui_push(ctx->self, "apps", NULL) == RV_OK)
        return;
    wanted = GAMES;
    if (kept)
        end_keeping(1); /* the kept games list is still as built */
}

/* The Extras pane beside the Apps row: how many packages and carts the folder holds. */
static const char *apps_caption(const struct rv_context *ctx)
{
    static char caption[16];
    (void)ctx;
    if (apps_count < 0)
        count_apps();
    rv_format(
        caption, sizeof caption,
        rv_text(self, apps_count == 1 ? RV_TEXT(app_count_one) : RV_TEXT(app_count)),
        apps_count);
    return caption;
}

/* Apple builds the list once, so what it holds follows the hooks that were bound
 * when it was built: dropped here so Apple builds it again on demand without
 * them. A list never built through the hooks holds nothing of ours. */
static void unload(void)
{
    if (kept)
        end_keeping(0);
    else if (service)
        clear_list();
    packages_unload();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_GameManifest_InitReader_call, on_manifest_reader),
    RV_HOOK_FILTER(RV_SITE_GameManifest_ReadWithOptionalSignature_entry, on_read_manifest),
    RV_HOOK_FILTER(RV_SITE_GameLoader_ReadVerifyAndDecryptExecutable_call, on_read_program),
    RV_HOOK_FILTER(RV_SITE_GamesService_BuildList_entry, on_build_list),
    RV_HOOK_FILTER(RV_SITE_GamesService_ScanBuiltInRoot_call, on_scan_built_in_root),
    RV_HOOK_FILTER(RV_SITE_GamesService_ScanDiskRoot_call, on_scan_disk_root),
    RV_HOOK_FILTER(RV_SITE_GameFiles_BuildPath_entry, on_build_path),
    RV_HOOK_FILTER(RV_SITE_GamesService_PlayedString_call, on_played_string),
    RV_HOOK_FILTER(RV_SITE_GamesService_PlayedTimesString_call, on_played_string),
    RV_HOOK_FILTER(RV_SITE_GamesService_GetArtworkId_entry, on_artwork_id),
    RV_HOOK_FILTER(RV_SITE_GamesService_GetArtworkPath_entry, on_artwork_path),
    RV_HOOK_FILTER(RV_SITE_GamesService_GetArtworkStorage_entry, on_artwork_storage),
    RV_HOOK_FILTER(RV_SITE_GameArtworkProvider_GetImageLocation_entry, on_artwork_file),
    RV_HOOK_FILTER(RV_SITE_GameFileService_PerformOpen_Open_call, on_game_file_open),
    RV_HOOK_FILTER(RV_SITE_GameFileService_PerformOpen_StoreSize_call, on_file_size),
    RV_HOOK_FILTER(RV_SITE_GameFileService_PerformSeek_Seek_call, on_file_seek),
    RV_HOOK_FILTER(RV_SITE_GameFileService_PerformList_BuildList_call, on_list_folder),
    RV_HOOK_FILTER(RV_SITE_MediaFile_Open_Open_call, on_media_file_open),
    RV_HOOK_FILTER(RV_SITE_MediaFile_Seek_Seek_call, on_file_seek),
    RV_HOOK_FILTER(RV_SITE_MediaFile_GetSize_GetSize_call, on_file_size),
    RV_HOOK_FILTER(RV_SITE_MediaFile_GetPosition_GetPosition_call, on_file_position),
    RV_HOOK_FILTER(RV_SITE_TrackData_CreateFileRecord_GetStat_call, on_file_stat),
};

static const struct rv_screen screens[] = {
    RV_SCREEN_STOCK("apps", RV_TEXT(apps), RV_STOCK_SCREEN_GAMES,
                    .closed = apps_closed),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(
        RV_MENU_EXTRAS, RV_EXTRAS_GAMES, RV_ROW_ACTION(RV_TEXT(apps), open_apps),
        .pane = RV_PANE(.caption_text = apps_caption, .bitmap = RV_BITMAP("apps"))),
};

static const struct rv_setting settings[] = {
    RV_SETTING_LOGGING(0),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_SETTINGS(settings),
    RV_HOOKS(hooks),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    packages_init(handle);
    return &extension;
}
