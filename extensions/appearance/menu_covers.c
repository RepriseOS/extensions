/* SPDX-License-Identifier: GPL-3.0-only */

/* Menu Covers. Off hides slot 0 from the menus and keeps Apple's audio
 * showcase, the covers the Main and Music menus page in behind the scenes,
 * from holding blocks of the block cache. At the library load the audio
 * album list is emptied before MediaArtworkProvider_LoadShowcases splits the
 * blocks, which makes slot 0 a showcase without albums: no window, no
 * session, no paging. Turned off later, the showcase is taken apart much as
 * MediaArtworkProvider_UnloadShowcases does it, for slot 0 alone. The album
 * lists exist only during a load, so covers turned on again come back with
 * the next load. The core's reload dialog offers one. Without it, the
 * library reloads once the main menu has sat idle for a minute. */

#include "ext.h"
#include "menu_covers.h"
#include "osos-2.0.5.h"
#include "rv_media.h"
#include "rvt.h"
#include "style.h"
#include <stddef.h>

/* Below Apple's idle timer of 120 s, after which a paused iPod sleeps. */
#define IDLE_RELOAD_MS (60 * 1000)
#define IDLE_CHECK_MS (15 * 1000)

const char *const menu_covers_labels[3] = {"Theme", "On", "Off"};
const char *const menu_covers_captions[3] = {
    "Use the Theme Default", "Covers in Main and Music", "Icons in Main and Music"};
static int choice; /* the setting */
static int8_t shown =
    -1; /* menu_covers_enabled() at the last follow, -1 before the first */
static uint8_t dropped; /* slot 0's albums left out of the last load or freed since */
static struct rv_timer *idle_timer; /* while covers wait for an idle reload */

void menu_covers_set(int value)
{
    choice = value;
}

int menu_covers_enabled(void)
{
    if (choice == COVERS_THEME)
        return !(style_flags() & RVT_FLAG_MENU_COVERS_OFF);
    return choice == COVERS_ON;
}

uint32_t menu_covers_query(uint32_t provider, uint32_t slot, const void *next)
{
    if (slot == 0 && !menu_covers_enabled())
        return 0;
    return api->hook_next(next, provider, slot, 0, 0, 0, 0);
}

static uint32_t blocks_for(uint32_t albums, uint32_t slot)
{
    uint32_t per_block = (uint32_t)MediaArtworkShowcaseAlbumsPerBlock[slot];
    return (albums + per_block - 1) / per_block;
}

/* LoadShowcases' split: a showcase with at most AlbumLimit albums takes the
 * blocks they need, the others share the rest evenly, the first ones taking
 * one block more. Slot 0 comes first, so lowering the total by its share
 * leaves every other slot what it gets with slot 0 in. */
static uint32_t audio_blocks(const uint32_t albums[4], uint32_t total)
{
    if (!albums[0])
        return 0;
    if (albums[0] <= (uint32_t)MediaArtworkShowcaseAlbumLimit[0])
        return blocks_for(albums[0], 0);
    int32_t rest = (int32_t)total;
    uint32_t shared = 0;
    for (uint32_t slot = 0; slot < 4; slot++) {
        if (!albums[slot])
            continue;
        if (albums[slot] <= (uint32_t)MediaArtworkShowcaseAlbumLimit[slot])
            rest -= (int32_t)blocks_for(albums[slot], slot);
        else
            shared++;
    }
    if (rest <= 0)
        return 0;
    return (uint32_t)rest / shared + ((uint32_t)rest % shared != 0);
}

/* (provider): the album lists are the import's, held in album_source until
 * LoadShowcases releases them. */
uint32_t menu_covers_load(uint32_t provider, const void *next)
{
    uint8_t *p = (uint8_t *)provider;
    void *source =
        MediaArtworkAlbumSourceRef_Get(p + MediaArtworkProvider_album_source);
    if (menu_covers_enabled() || !source) {
        dropped = 0;
        return api->hook_next(next, provider, 0, 0, 0, 0, 0);
    }
    uint32_t albums[4];
    for (uint32_t slot = 0; slot < 4; slot++)
        albums[slot] = U32Vector_Size(MediaArtworkAlbumSource_GetSlot(source, slot));
    dropped = albums[0] != 0;
    uint32_t *total = &RV_FIELD(p, MediaArtworkProvider_showcase_blocks, uint32_t);
    uint32_t audio = audio_blocks(albums, *total);
    if (audio > *total)
        audio = *total;
    /* begin, end, capacity: end at begin empties the list, and the source
     * frees the storage */
    uint32_t **audio_albums = MediaArtworkAlbumSource_GetSlot(source, 0);
    audio_albums[1] = audio_albums[0];
    *total -= audio;
    uint32_t result = api->hook_next(next, provider, 0, 0, 0, 0, 0);
    *total += audio;
    return result;
}

static int audio_loaded(uint8_t *provider)
{
    return provider &&
           MediaArtworkShowcase_HasAlbums(provider + MediaArtworkProvider_showcases);
}

/* Stop pauses paging and every session; the next menu activation starts the
 * other showcases again. A current_slot of 0 would make it apply budgets to
 * a showcase without albums, which aborts. */
static void free_audio(uint8_t *provider)
{
    uint8_t *showcase = provider + MediaArtworkProvider_showcases;
    uint8_t *window = provider + MediaArtworkProvider_windows;
    MediaArtworkProvider_Stop(provider);
    Lock_Acquire(provider + MediaArtworkProvider_lock);
    void **session = &RV_FIELD(showcase, MediaArtworkShowcase_session, void *);
    if (*session)
        ArtworkSession_Delete(*session);
    *session = NULL;
    /* The fill entry is read only when the vector grows. */
    MediaArtworkShowcase_ResizeAlbums(showcase + MediaArtworkShowcase_albums, 0, NULL);
    RV_FIELD(showcase, MediaArtworkShowcase_block_budget, uint32_t) = 0;
    RV_FIELD(provider, MediaArtworkProvider_albums_total, int32_t) -=
        RV_FIELD(window, MediaArtworkShowcaseWindow_count, int32_t);
    MediaArtworkShowcaseWindow_Construct(window);
    RV_FIELD(provider, MediaArtworkProvider_pending, int32_t) = 0;
    if (RV_FIELD(provider, MediaArtworkProvider_current_slot, int8_t) == 0)
        RV_FIELD(provider, MediaArtworkProvider_current_slot, int8_t) = -1;
    Lock_Release(provider + MediaArtworkProvider_lock);
    dropped = 1;
}

/* The reload pops to the main menu; anywhere else it could leave a lock
 * screen, a game or a recording. */
static int on_main_menu(void)
{
    uint8_t *top = RV_FIELD(Navigator_Get(), Navigator_top_controller, uint8_t *);
    return top &&
           RV_FIELD(top + MainMediaMenuController_screen_definition,
                    ScreenDefinition_screen, uint32_t) == RES_MainMenus_Main_Screen;
}

static void idle_check(void *arg)
{
    (void)arg;
    if (!menu_covers_enabled() || !dropped) {
        rv_timer_cancel(api, self, &idle_timer);
        return;
    }
    if (rv_input_idle_ms() >= IDLE_RELOAD_MS && !rv_player_playing() &&
        on_main_menu() && api->media_library_reload(self) == RV_OK)
        rv_timer_cancel(api, self, &idle_timer);
}

static const char *const offers[] = {
    "Menu covers come back when the music library loads. Reloading now stops playback "
    "and returns to the main menu. Later reloads once the iPod rests on the main menu "
    "for a minute with nothing playing.",
    "This theme shows menu covers. They come back when the music library loads. "
    "Reloading now stops playback and returns to the main menu. Later reloads once the "
    "iPod rests on the main menu for a minute with nothing playing.",
};

void menu_covers_follow(enum follow_cause cause)
{
    int on = menu_covers_enabled();
    if (on == shown)
        return;
    int first = shown < 0;
    shown = (int8_t)on;
    uint8_t *provider = MediaArtworkProvider;
    if (!on) {
        rv_timer_cancel(api, self, &idle_timer);
        if (audio_loaded(provider))
            free_audio(provider);
        return;
    }
    if (first || !dropped)
        return;
    /* The offer's Later leaves the covers to the idle reload. Reload loads
     * them. The load ends the wait. */
    if (cause != FOLLOW_LOAD && cause != FOLLOW_SCHEDULE)
        api->media_library_reload_offer(self, "Menu Covers",
                                        offers[cause == FOLLOW_LOOK], NULL);
    if (!idle_timer)
        idle_timer = api->timer_start(self, IDLE_CHECK_MS, 1, idle_check, NULL);
}
