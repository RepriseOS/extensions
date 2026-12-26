/* SPDX-License-Identifier: GPL-3.0-only */

/* Menu Covers. Off hides slot 0 from the menus and keeps Apple's audio
 * showcase, the covers the Main and Music menus page in behind the scenes,
 * from holding blocks of the block cache. At the library load the audio
 * album list is emptied before MediaArtworkProvider_LoadShowcases splits the
 * blocks, which makes slot 0 a showcase without albums: no window, no
 * session, no paging. Turned off later, the showcase is taken apart much as
 * MediaArtworkProvider_UnloadShowcases does it, for slot 0 alone. The album
 * lists exist only during a load, so covers turned on again come back with
 * the next load. The core's reload dialog offers one. Without it, the library
 * reloads once the main menu has sat idle for a minute. Full-width menus hide
 * the covers and keep the showcase until the next load leaves it out. A change
 * to full width and back before that needs no reload. */

#include "ext.h"
#include "menu_covers.h"
#include "menu_layout.h"
#include "osos-2.0.5.h"
#include "rv_media.h"
#include "rvt.h"
#include "style.h"
#include <stddef.h>

/* Below Apple's idle timer of 120 s, after which a paused iPod sleeps. */
#define IDLE_RELOAD_MS (60 * 1000)
#define IDLE_CHECK_MS (15 * 1000)

const rv_text_id menu_covers_labels[3] = {RV_TEXT(theme), RV_TEXT_STOCK(on),
                                          RV_TEXT_STOCK(off)};
const rv_text_id menu_covers_captions[3] = {RV_TEXT(covers, use_theme_default),
                                            RV_TEXT(covers, in_main_and_music),
                                            RV_TEXT(covers, icons_in_main_and_music)};
static int choice; /* the setting */
/* covers_shown() and menu_covers_enabled() at the last follow, -1 before the first */
static int8_t shown = -1, enabled = -1;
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

/* The menus have a pane and its covers are on. */
static int covers_shown(void)
{
    return menu_covers_enabled() && !menu_layout_full();
}

uint32_t menu_covers_query(uint32_t provider, uint32_t slot, const void *next)
{
    if (slot == 0 && !covers_shown())
        return 0;
    return rv_hook_next(next, provider, slot, 0, 0, 0, 0);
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
    if (covers_shown() || !source) {
        dropped = 0;
        return rv_hook_next(next, provider, 0, 0, 0, 0, 0);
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
    uint32_t result = rv_hook_next(next, provider, 0, 0, 0, 0, 0);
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
           RV_FIELD(top + MainMediaMenuScreenController_screen_definition,
                    ScreenDefinition_screen, uint32_t) == RES_MainMenus_Main_Screen;
}

static void idle_check(void *arg)
{
    (void)arg;
    if (!covers_shown() || !dropped) {
        rv_timer_cancel(self, &idle_timer);
        return;
    }
    if (rv_input_idle_ms() >= IDLE_RELOAD_MS && !rv_player_playing() &&
        on_main_menu() && rv_media_library_reload(self) == RV_OK)
        rv_timer_cancel(self, &idle_timer);
}

static const rv_text_id offers[] = {RV_TEXT(covers, offer),
                                    RV_TEXT(covers, offer_theme)};

void menu_covers_follow(enum follow_cause cause)
{
    int on = covers_shown(), keep = menu_covers_enabled();
    uint8_t *provider = MediaArtworkProvider;
    if (keep != enabled && !keep && audio_loaded(provider))
        free_audio(provider);
    enabled = (int8_t)keep;
    if (on == shown)
        return;
    int first = shown < 0;
    shown = (int8_t)on;
    if (!on) {
        rv_timer_cancel(self, &idle_timer);
        return;
    }
    if (first || !dropped)
        return;
    /* The offer's Later leaves the covers to the idle reload. Reload loads
     * them. The load ends the wait. */
    if (cause != FOLLOW_LOAD && cause != FOLLOW_SCHEDULE)
        rv_media_library_reload_offer(self, rv_text(self, RV_TEXT(menu_covers)),
                                      rv_text(self, offers[cause == FOLLOW_LOOK]), NULL,
                                      NULL);
    if (!idle_timer)
        idle_timer = rv_timer_start(self, IDLE_CHECK_MS, 1, idle_check, NULL);
}
