/* SPDX-License-Identifier: GPL-3.0-only */

/* Better Reboot. A restart, with Menu and Center or from the menu, goes easy on the
 * ears: the music fades out under a spinner on the darkened screen, and what makes a noise
 * when a reset cuts it off is turned off before.
 *
 * The OS starts without a song. This extension keeps the queue, the song and the position
 * in two files and brings them back, paused, once the iPod has started.
 *
 * A song is only saved while a restart is near, and forgotten once it is not:
 *
 * - Menu and Center are held. The hardware restarts the iPod after some seconds,
 *   without a warning. The menus do not get to know of the two buttons. The song is
 *   saved soon after they are down. Only then do the fade and the spinner begin, which
 *   would stand still during the save.
 * - Restart iPod or Shut Down was chosen.
 * - The iPod falls asleep. Its battery may be empty before somebody wakes it.
 * - The battery is almost empty while the music plays. */

#include "quiet.h"
#include "state.h"
#include "veil.h"
#include "../shared/fade.h"
#include "../shared/home_caption.h"
#include "../shared/home_icon.h"
#include "rv_media.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"

enum {
    POLL_MS = 500,
    POLLS_PER_MINUTE = 60000 / POLL_MS,
    LAST_OF_BATTERY = 12, /* of 256, where the OS shows the last of its 22 steps */
    FALL_MS = 400,        /* over before the next poll */
    SOUND_POLL_MS = 50,
    SOUND_POLLS = 5000 / SOUND_POLL_MS, /* at most, for the first sound */
    PAUSE_POLLS = 500 / SOUND_POLL_MS,  /* until the audio task has ended the output */
    RESTART_BUTTONS = WheelButton_Menu | WheelButton_Center,
    DISK_CLIENT = 0x23,  /* as ScreenLockService_SaveLockFile, on the UI task too */
    DISK_LINGERS = 1000, /* ms after a save, as there */
};

enum { ON_MAIN_MENU = 2, RESUME, AUTOSAVE, DOCK_FADE }; /* the settings */

rv_extension_handle self;

/* UI task. */
static struct rv_timer *timer;

/* What the settings say. */
static uint8_t resume; /* save a song at all */
static uint32_t
    autosave_wait;         /* polls between two saves on a low battery, 0 for none */
static uint32_t dock_fade; /* ms */

static uint8_t starting; /* the saved song has not come back yet */
static uint8_t settled;  /* polls since the menus are there */

static enum { NOTHING, RESTART, SHUT_DOWN } chosen; /* in the menus */

/* Why a song is saved. */
static uint8_t pressed; /* the buttons are down, or as good as */
static uint8_t asleep;  /* the iPod is, or about to be */
static uint8_t low;     /* the battery is */

static uint8_t due; /* a save for the battery */
static uint32_t battery_polls;

static enum { NO_FALL, FALLING, FALLEN } fall; /* the music, for a restart */

static uint8_t disk_held;

static uint8_t unheard; /* TouchwheelTask: the buttons nobody hears being let go */

/* While the song comes back. */
static struct rv_timer *sound;
static uint32_t polls, position, moves;
static uint8_t silent; /* no sound yet */
static void *track;    /* the one started here */

/* The disk gets time to start before a write. While somebody holds it, the iPod does
 * not fall asleep either. TaskMessage_PostBegin would wait for good on an iPod that
 * is asleep already. */
static void hold_disk(void)
{
    if (disk_held ||
        !RV_FIELD(PowerController_Instance, PowerController_awake, uint8_t))
        return;
    disk_held = 1;
    TaskMessage_PostBegin(DISK_CLIENT, 0);
}

static void release_disk(void)
{
    if (disk_held)
        TaskMessage_PostEndAfter(DISK_CLIENT, DISK_LINGERS);
    disk_held = 0;
}

/* The iPod has started, and neither a computer nor the loading of the library has
 * the disk. */
static int ready(void)
{
    return App && PowerController_Instance &&
           RV_FIELD(App, App_disk_mode_state, uint8_t) == DiskModeState_Idle;
}

static void save(void)
{
    void *player = rv_player_lock();
    struct queue *queue = queue_save(player, MediaPlayer_GetPosition(player));
    rv_player_unlock(player);
    if (queue)
        state_write(queue);
    else
        state_forget();
    rv_free(self, queue);
}

static void end_sound(void)
{
    rv_timer_cancel(self, &sound);
    fall = NO_FALL;
    fade_end();
}

/* What was written a moment ago reaches the storage. */
static void flush_storage(void)
{
    uint32_t access[VolumeAccess_bytes / 4];
    VolumeAccess_Init(access, 0);
    void *volume = FileVolumeRef_GetFileSystem(access, 1);
    typedef int (*flush)(void *volume);
    if (volume)
        RV_FIELD(*(void **)volume, FatVolume_flush_method, flush)(volume);
    VolumeAccess_Destroy(access);
}

/* The position can be an old one until the song runs, so it has to move twice. */
static void on_sound(void *arg)
{
    (void)arg;
    void *player = rv_player_lock();
    polls--;
    if (silent) {
        uint32_t last = position;
        position = MediaPlayer_GetPosition(player);
        moves += position > last;
        if (moves == 2 || !polls) {
            silent = 0;
            polls = PAUSE_POLLS;
            /* Another song may have been chosen by now. */
            if (RV_FIELD(player, MediaPlayer_current_track, void *) == track)
                MediaPlayer_Pause(player);
        }
    } else if (!polls) {
        end_sound();
    }
    rv_player_unlock(player);
}

/* MediaTrack_StartPaused is silent only if the sound was paused before, so the song
 * starts in silence and pauses once it runs. */
static void start(void *player, int place, uint32_t from)
{
    fade_silence();
    MediaPlayer_ClearPreparedTrack(player);
    Audio_SetPlaybackSource(RV_FIELD(player, MediaPlayer_playback_source, void *));
    /* PlayIndex drops a start beyond the end of the song that is current before. */
    MediaPlayer_SetCurrentIndex(player, place, 0);
    MediaPlayer_PlayIndex(player, place, 0, from, 0);
    track = RV_FIELD(player, MediaPlayer_current_track, void *);
    silent = 1;
    polls = SOUND_POLLS;
    position = MediaPlayer_GetPosition(player);
    moves = 0;
}

static void come_back(void)
{
    struct queue *queue = state_read();
    /* It comes back once, and if this start fails, the next one does not try again. */
    state_forget();
    if (!queue || !resume) {
        rv_free(self, queue);
        return;
    }
    sound = rv_timer_start(self, SOUND_POLL_MS, 1, on_sound, NULL);
    void *player = rv_player_lock();
    int place = -1;
    /* A song chosen before plays on. */
    if (sound && !RV_FIELD(player, MediaPlayer_current_track, void *))
        place = queue_load(player, queue);
    if (place >= 0)
        start(player, place, queue->position);
    else
        rv_timer_cancel(self, &sound);
    rv_player_unlock(player);
    rv_free(self, queue);
}

/* Its level changes slowly, and to read it takes a while. */
static void look_at_battery(void)
{
    if (++battery_polls < autosave_wait)
        return;
    battery_polls = 0;
    if (!autosave_wait) {
        low = 0;
        return;
    }
    low = Battery_GetChargeFraction() < LAST_OF_BATTERY &&
          !Power_IsExternalPowerConnected();
    due = low && MediaPlayer_IsPlaying(MediaPlayer_GetInstance());
}

static void on_poll(void *arg);

/* A whole period from now on. Without memory for that the old one goes on. */
static void start_timer(void)
{
    struct rv_timer *next = rv_timer_start(self, POLL_MS, 1, on_poll, NULL);
    if (!next)
        return;
    rv_timer_cancel(self, &timer);
    timer = next;
}

static void on_poll(void *arg)
{
    (void)arg;
    if (!ready()) {
        end_sound();
        veil_hide();
        quiet_end();
        release_disk();
        settled = 0;
        chosen = NOTHING;
        return;
    }
    if (starting || sound) {
        if (sound || !queue_library() || ++settled < 2)
            return;
        starting = 0;
        hold_disk();
        come_back();
        release_disk();
        return;
    }
    if (fall == FALLING) {
        void *player = rv_player_lock();
        MediaPlayer_Pause(player);
        rv_player_unlock(player);
        fall = FALLEN;
        return;
    }
    uint32_t down = RV_FIELD(WheelState, WheelState_buttons, volatile uint32_t);
    int restart = chosen || (down & RESTART_BUTTONS) == RESTART_BUTTONS;
    if (fall == FALLEN) { /* and the audio task has ended the output */
        end_sound();
        if (restart)
            quiet_start(dock_fade);
    }
    if (chosen && quiet_is_done()) {
        flush_storage();
        if (chosen == SHUT_DOWN) {
            Hibernate_Enter(1); /* stops the disk, and is off after that */
        } else {
            TaskMessage_PostKind4(); /* as RepriseOS does before a reset */
            ResetSocAndWait();
        }
        return;
    }
    if (!restart && pressed) {
        pressed = 0;
        veil_hide();
        quiet_end();
    }
    if (RV_FIELD(PowerController_Instance, PowerController_clicks_enabled, uint8_t))
        asleep = 0; /* somebody uses the iPod */
    look_at_battery();
    int begins = restart && !pressed, saves = (begins && resume) || due;
    int forgets = !saves && state_is_there() && !pressed && !asleep && !low;
    int saves_all = begins && chosen; /* play counts, settings, all the rest */
    if (saves || forgets || saves_all) {
        if (!disk_held) {
            hold_disk();
            return;
        }
        if (saves)
            save();
        else
            state_forget();
        void *browser = RV_FIELD(App, App_browser, void *);
        if (saves_all && browser)
            System_SaveAll(browser);
    }
    due = 0;
    if (!begins) {
        if (!chosen)
            release_disk();
        return;
    }
    /* From here on the music pauses, whatever the buttons do. */
    pressed = 1;
    fall = FALLING;
    veil_show(chosen ? NULL : rv_text(self, RV_TEXT(keep_holding)));
    fade_fall(FALL_MS);
    if (!chosen)
        release_disk();
    /* The next poll was due since this one began, and the save may have taken as
     * long. It would pause the music at once. */
    start_timer();
}

/* The OS pauses the music right after this and sleeps, or comes back after a second as
 * long as somebody holds the disk. */
static uint32_t on_falling_asleep(const void *next)
{
    if (resume && !starting && !sound && !asleep && ready()) {
        hold_disk();
        save();
        release_disk();
        asleep = 1;
    }
    return rv_hook_next(next, 0, 0, 0, 0, 0, 0);
}

/* The OS then has no button down: the timer for a held one stops, and the menus do not hear
 * any more when one is let go. Its routine returns with `mov pc, lr`, to ARM code only. */
#ifdef __arm__
RV_ARM
#endif
static void let_go_of_all_buttons(void)
{
    Input_ReleaseAllKeys();
}

/* TouchwheelTask, for each button that goes down or is let go: does it count? The menus
 * act on a button when it is let go, or once it was held for half a second. The buttons of
 * a restart shall do neither. When the second one goes down, the first one is let go
 * unheard, and the second one does not count. A game gets each button from here, so it is
 * not told either when one of the two is let go. The task has a stack of 1 KB. */
static uint32_t on_button(uint32_t key, uint32_t down, const void *next)
{
    uint32_t all = RV_FIELD(WheelState, WheelState_buttons, volatile uint32_t);
    if (down && all == RESTART_BUTTONS) {
        let_go_of_all_buttons();
        unheard = RESTART_BUTTONS;
        return 0;
    }
    uint32_t button = key == UIKey_Menu     ? WheelButton_Menu
                      : key == UIKey_Center ? WheelButton_Center
                                            : 0;
    uint32_t skip = !down && (unheard & button);
    unheard &= (uint8_t)~button;
    /* The OS has notes of its own about a button that it ignored. */
    uint32_t counts = rv_hook_next(next, key, down, 0, 0, 0, 0);
    return skip ? 0 : counts;
}

/* The clock starts again at 0 when the iPod wakes from deep sleep. A timer left
 * running would be late by the time before. */
static uint32_t on_deep_sleep(uint32_t mode, const void *next)
{
    uint32_t woken_by = rv_hook_next(next, mode, 0, 0, 0, 0, 0);
    start_timer();
    return woken_by;
}

/* The core calls this once everything has loaded. */
static void setting_changed(uint16_t key)
{
    static const uint8_t minutes[] = {0, 1, 2, 5, 10, 15, 30};
    (void)key;
    resume = !!rv_setting_get_int(self, RESUME);
    autosave_wait =
        resume ? minutes[rv_setting_get_int(self, AUTOSAVE)] * POLLS_PER_MINUTE : 0;
    dock_fade = (uint32_t)rv_setting_get_int(self, DOCK_FADE) * 500;
    if (!timer)
        start_timer();
}

/* The storage gets a whole period to start up. */
static void choose(int what)
{
    if (chosen || !ready())
        return;
    chosen = what;
    hold_disk();
    start_timer();
}

static void on_restart(const struct rv_context *ctx)
{
    (void)ctx;
    choose(RESTART);
}

static void on_shut_down(const struct rv_context *ctx)
{
    (void)ctx;
    choose(SHUT_DOWN);
}

/* The arrows of Apple's sync screen, where that has them. */
static const struct home_icon arrows = {
    .symbol = RES_DiskModeImage_SyncArrow1,
    .side = 76,
    .left = 21,
    .top = 19,
    .mark = 5,
};

static uint32_t on_property(void *model, uint32_t type, uint32_t property,
                            uintptr_t *out, const void *next)
{
    uint32_t found =
        rv_hook_next(next, (uint32_t)model, type, property, (uint32_t)out, 0, 0);
    if (found)
        home_icon_draw(&arrows, type, out);
    return found;
}

static uint32_t on_draw_text(void *view, const char *text, void *argument,
                             const void *next)
{
    static const rv_text_id caption = RV_TEXT(caption, home);
    return home_caption_draw(&caption, 1, view, text, argument, next);
}

static void unload(void)
{
    end_sound();
    veil_hide();
    quiet_end();
    release_disk();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_RAW_SITE(0), on_falling_asleep), /* falling_asleep */
    RV_HOOK_FILTER(RV_RAW_SITE(1), on_button),         /* button */
    RV_HOOK_FILTER(RV_SITE_Sleep_Request_call, on_deep_sleep),
    RV_HOOK_FILTER(RV_SITE_Settings_Property_slot, on_property),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_slot, on_draw_text),
};

static const rv_text_id minutes_labels[] = {
    RV_TEXT_STOCK(off),    RV_TEXT(minutes, m1),  RV_TEXT(minutes, m2),
    RV_TEXT(minutes, m5),  RV_TEXT(minutes, m10), RV_TEXT(minutes, m15),
    RV_TEXT(minutes, m30),
};

static const rv_text_id minutes_captions[] = {
    RV_TEXT(caption, no_autosave), RV_TEXT(caption, autosave),
    RV_TEXT(caption, autosave),    RV_TEXT(caption, autosave),
    RV_TEXT(caption, autosave),    RV_TEXT(caption, autosave),
    RV_TEXT(caption, autosave),
};

static const rv_text_id seconds_labels[] = {
    RV_TEXT_STOCK(off),     RV_TEXT(seconds, s0_5), RV_TEXT(seconds, s1),
    RV_TEXT(seconds, s1_5), RV_TEXT(seconds, s2),   RV_TEXT(seconds, s2_5),
    RV_TEXT(seconds, s3),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(ON_MAIN_MENU, 0, 0),
    RV_SETTING_BOOL(RESUME, 0, 1),
    RV_SETTING_CHOICE(AUTOSAVE, RV_TEXT(autosave), 3, minutes_labels,
                      .captions = minutes_captions),
    RV_SETTING_SLIDER(DOCK_FADE, RV_TEXT(anti_pop), 2, seconds_labels),
};

static const struct rv_row rows[] = {
    RV_ROW_ACTION(RV_TEXT(restart_now), on_restart),
    RV_ROW_ACTION(RV_TEXT(shut_down), on_shut_down),
    RV_ROW_SETTING(RV_TEXT(resume_song), RESUME),
    RV_ROW_SETTING(RV_TEXT(autosave), AUTOSAVE),
    RV_ROW_SETTING(RV_TEXT(anti_pop), DOCK_FADE),
};

static const struct rv_pane panes[] = {
    {.caption = RV_TEXT(caption, restart_now),
     .bitmap = RV_BITMAP("settings-better-reboot")},
    {.caption = RV_TEXT(caption, shut_down), .bitmap = RV_BITMAP("settings-shut-down")},
    {.caption = RV_TEXT(caption, resume_song),
     .bitmap = RV_BITMAP("settings-resume-song")},
    {.caption = RV_TEXT(caption, autosave), .bitmap = RV_BITMAP("settings-autosave")},
    {.caption = RV_TEXT(caption, anti_pop), .bitmap = RV_BITMAP("settings-anti-pop")},
};

static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("settings", RV_TEXT_MANIFEST_NAME, rows, panes,
                         .layout = RV_LAYOUT_SPLIT),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LEGAL,
                  RV_ROW_PUSH(RV_TEXT_MANIFEST_NAME, "settings"),
                  .pane = RV_PANE(.caption = RV_TEXT(caption, settings),
                                  .bitmap = RV_BITMAP("settings-better-reboot"))),
    RV_MENU_ENTRY(RV_MENU_MAIN, 0, RV_ROW_ACTION(RV_TEXT(restart), on_restart),
                  .shown_by = ON_MAIN_MENU,
                  .pane = RV_PANE(.caption = RV_TEXT(caption, home),
                                  .bitmap = RV_BITMAP("home"))),
};

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
    .setting_changed = setting_changed,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    starting = 1;
    return &descriptor;
}
