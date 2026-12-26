/* SPDX-License-Identifier: GPL-3.0-only */

/* Resume on Restart. The OS starts without a song. This extension keeps the queue,
 * the song and the position in two files and brings them back, paused, once the
 * iPod has started.
 *
 * A song is only saved while a restart is near, and forgotten once it is not:
 *
 * - Menu and Center are held. The hardware restarts the iPod after some seconds,
 *   without a warning. The menus do not get to know of the two buttons. The song is
 *   saved soon after they are down. Only then does the music fade out, under a spinner
 *   on the darkened screen that would stand still during the save.
 * - The iPod falls asleep. Its battery may be empty before somebody wakes it.
 * - The battery is almost empty while the music plays. */

#include "state.h"
#include "veil.h"
#include "../shared/fade.h"
#include "rv_media.h"
#include "rv_menus.h"
#include "rv_sites.h"
#include "rv_ui.h"

enum {
    POLL_MS = 500,
    BATTERY_POLLS = 5 * 60000 / POLL_MS,
    LAST_OF_BATTERY = 12, /* of 256, where the OS shows the last of its 22 steps */
    FALL_MS = 400,        /* over before the next poll */
    SOUND_POLL_MS = 50,
    SOUND_POLLS = 5000 / SOUND_POLL_MS, /* at most, for the first sound */
    PAUSE_POLLS = 500 / SOUND_POLL_MS,  /* until the audio task has ended the output */
    RESTART_BUTTONS = WheelButton_Menu | WheelButton_Center,
    DISK_CLIENT = 0x23,  /* as ScreenLockService_SaveLockFile, on the UI task too */
    DISK_LINGERS = 1000, /* ms after a save, as there */
};

enum { RESUME = 1 }; /* the setting */

rv_extension_handle self;

/* UI task. Runs while the setting is on. */
static struct rv_timer *timer;

static uint8_t starting; /* the saved song has not come back yet */
static uint8_t settled;  /* polls since the menus are there */

/* Why a song is saved. */
static uint8_t pressed; /* the buttons are down */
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
    if (!queue)
        return;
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
    if (++battery_polls < BATTERY_POLLS)
        return;
    battery_polls = 0;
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
        release_disk();
        settled = 0;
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
    if (fall == FALLEN) /* and the audio task has ended the output */
        end_sound();
    uint32_t down = RV_FIELD(WheelState, WheelState_buttons, volatile uint32_t);
    int restart = (down & RESTART_BUTTONS) == RESTART_BUTTONS;
    if (!restart && pressed) {
        pressed = 0;
        veil_hide();
    }
    if (RV_FIELD(PowerController_Instance, PowerController_clicks_enabled, uint8_t))
        asleep = 0; /* somebody uses the iPod */
    look_at_battery();
    int wanted = (restart && !pressed) || due;
    if (!wanted && (pressed || asleep || low || !state_is_there())) {
        release_disk();
        return;
    }
    if (!disk_held) {
        hold_disk();
        return;
    }
    if (wanted)
        save();
    else
        state_forget();
    release_disk();
    due = 0;
    if (restart && !pressed) {
        /* From here on the music pauses, whatever the buttons do. */
        pressed = 1;
        fall = FALLING;
        veil_show(rv_text(self, RV_TEXT(keep_holding)));
        fade_fall(FALL_MS);
        /* The next poll was due since this one began, and the save may have taken as
         * long. It would pause the music at once. */
        start_timer();
    }
}

/* The OS pauses the music right after this and sleeps, or comes back after a second as
 * long as somebody holds the disk. */
static uint32_t on_falling_asleep(const void *next)
{
    if (timer && !starting && !sound && !asleep && ready()) {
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
    if (timer && down && all == RESTART_BUTTONS) {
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
    if (timer)
        start_timer();
    return woken_by;
}

static void setting_changed(uint16_t key)
{
    (void)key;
    int on = rv_setting_get_int(self, RESUME);
    if (on) {
        start_timer();
    } else {
        rv_timer_cancel(self, &timer);
        end_sound();
        veil_hide();
        if (ready()) {
            hold_disk();
            state_forget();
        }
        release_disk();
    }
}

static void unload(void)
{
    end_sound();
    veil_hide();
    release_disk();
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_RAW_SITE(0), on_falling_asleep), /* falling_asleep */
    RV_HOOK_FILTER(RV_RAW_SITE(1), on_button),         /* button */
    RV_HOOK_FILTER(RV_SITE_Sleep_Request_call, on_deep_sleep),
};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(RESUME, RV_TEXT(resume_song), 1),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_REPEAT,
                  RV_ROW_SETTING(RV_TEXT(resume_song), RESUME),
                  .pane = RV_PANE(.caption = RV_TEXT(caption, settings),
                                  .bitmap = RV_BITMAP("settings-resume-on-restart"))),
};

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
    .setting_changed = setting_changed,
    RV_HOOKS(hooks),
    RV_SETTINGS(settings),
    RV_ENTRIES(entries),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    starting = 1;
    return &descriptor;
}
