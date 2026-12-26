/* SPDX-License-Identifier: GPL-3.0-only */
#include <dlfcn.h>
#include <sys/mman.h>
#include "../../shared/test_ipod.h"
#include "rv_menus.h"
#include "../chip.h"

enum { SECOND = 1000, MINUTE = 60 * SECOND, HOUR = 60 * MINUTE };

rv_extension_handle self; /* of test_ipod.h; the extension has its own */

/* The settings, by their names in the menu. The core stores them; -1 is "as declared". */
static const struct rv_descriptor *extension;
static int32_t stored[8];

static const struct rv_setting *setting(const char *name)
{
    const struct rv_screen *page = &extension->screens[0];
    for (uint32_t i = 0; i < page->list.count; i++)
        if (page->list.rows[i].kind == RV_ROW_KIND_SETTING &&
            !strcmp(rv_text(self, page->list.rows[i].label), name))
            for (uint32_t k = 0; k < extension->setting_count; k++)
                if (extension->settings[k].key == page->list.rows[i].key)
                    return &extension->settings[k];
    assert(!"no such setting");
    return NULL;
}

int32_t rv_setting_get_int(rv_extension_handle handle, uint16_t key)
{
    (void)handle;
    for (uint32_t k = 0; k < extension->setting_count; k++)
        if (extension->settings[k].key == key)
            return stored[k] < 0 ? extension->settings[k].fallback : stored[k];
    assert(!"not declared");
    return 0;
}

/* As a row or its screen does it: the value with this label. */
static void set(const char *name, const char *label)
{
    const struct rv_setting *s = setting(name);
    int32_t value = -1;
    if (s->type == RV_SETTING_TYPE_BOOL)
        value = !strcmp(label, "On");
    for (uint32_t i = 0; i < s->label_count; i++)
        if (!strcmp(rv_text(self, s->labels[i]), label))
            value = (int32_t)i;
    assert(value >= s->minimum && value <= s->maximum);
    stored[s - extension->settings] = value;
    extension->setting_changed(s->key);
}

/* The buttons and the power controller. */
uint8_t WheelState[WheelState_buttons + 4];
static uint8_t power[PowerController_awake + 1];
void *PowerController_Instance = power;
static uint32_t charge; /* of 256 */
static int plugged_in;

uint32_t Battery_GetChargeFraction(void)
{
    return charge;
}

uint8_t Power_IsExternalPowerConnected(void)
{
    return (uint8_t)plugged_in;
}

#define BUTTONS RV_FIELD(WheelState, WheelState_buttons, uint32_t)
#define AWAKE RV_FIELD(power, PowerController_awake, uint8_t)
/* 0 from the way into sleep to the screen after it. */
#define IN_USE RV_FIELD(power, PowerController_clicks_enabled, uint8_t)

/* The storage. It runs while a client holds it, and starts up in half a second. */
static int held, holds, slow_writes;
static uint32_t held_since, held_until;

void TaskMessage_PostBegin(uint32_t client, uint32_t flag)
{
    assert(client && client < 0x3d && !flag);
    assert(AWAKE); /* or the OS waits here for good */
    if (!held)
        held_since = now;
    held = 1;
    holds++;
}

void TaskMessage_PostEndAfter(uint32_t client, int milliseconds)
{
    assert(client && milliseconds == 1000 && held);
    held = 0;
    held_until = now;
}

/* The display. Its registers are where the iPod has them. */
enum {
    LAYER = 3,
    APPLES_LAYERS = 0x41118161,
    /* From Window_AttachToLayer: the screen before layers 3, 1 and 2, and behind them. */
    SCREEN_FIRST = 0x0201,
    SCREEN_LAST = 0x0200,
    DARK = 0x99,
    WIDTH = 320,
    HEIGHT = 240
};

#define PIPE(field) RV_FIELD((uint8_t *)DISPLAY_PIPE_BASE, field, volatile uint32_t)
#define SLOT(field)                                                                    \
    PIPE(DisplayPipe_slot0 + LAYER * DisplayPipe_slot_step + DisplaySlot_##field)
#define SHOWN (PIPE(DisplayPipe_control) & DisplayLayerEnable_Layer3)

static int frames, no_font, icons_asked, fonts_set;
static uint8_t petals[6][BMap_payload + 13 * 8];

void *DisplayPipe_Get(void)
{
    return power;
}

void DisplayPipe_RequestFrame(void *display)
{
    assert(display == power);
    frames++;
}

void *UI_GetResourceService(void)
{
    return petals;
}

/* Every spoke is a full rectangle here, and the icons of the home screen are missing. */
void *ResourceService_GetBitmap(void *service, uint32_t id)
{
    if (id == RES_DiskModeImage_SyncIcon || id == RES_DiskModeImage_SyncArrow1) {
        icons_asked++;
        return NULL;
    }
    static const uint8_t sizes[][2] = {{3, 12}, {9, 13}, {12, 9},
                                       {12, 3}, {12, 9}, {9, 13}};
    assert(service == petals && id >= RES_BigDaisyPetal0 && id <= RES_BigDaisyPetal5);
    uint32_t which = id - RES_BigDaisyPetal0;
    uint8_t *petal = petals[which];
    memset(petal, 0xff, sizeof petals[0]);
    petal[BMap_format] = BMapFormat_Mask4;
    RV_FIELD(petal, BMap_stride, uint16_t) = 8;
    int32_t bounds[] = {0, 0, sizes[which][1], sizes[which][0]};
    memcpy(petal + BMap_bounds, bounds, sizeof bounds);
    return petal;
}

/* Apple's text, as a box for every byte. */
enum { LETTER_WIDTH = 9, LETTER_HEIGHT = 12, TEXT_TOP = 150, TEXT_BOTTOM = 180 };

static const char *written; /* the last text */
static uint8_t *canvas;
static int pen_x, baseline;

void Font_Construct(uint32_t *font, const char *family, uint32_t size, uint8_t style)
{
    assert(!strcmp(family, "Helvetica") && size && style == FontStyle_Bold);
    font[0] = no_font ? 0 : 7;
}

void *Bitmap_Construct(void *bitmap)
{
    return bitmap;
}

void *Bitmap_Destroy(void *bitmap)
{
    return bitmap;
}

void *GraphicsContext_InitFromBitmapResource(void *context, void *bitmap,
                                             const void *resource)
{
    assert(bitmap && RV_FIELD(resource, BMap_format, uint16_t) == BMapFormat_BGRA8888);
    assert(RV_FIELD(resource, BMap_stride, uint16_t) == WIDTH * 4);
    assert(RV_FIELD(resource, BMap_depth, uint16_t) == 32);
    canvas = (uint8_t *)resource;
    return context;
}

void GraphicsContext_Destroy(void *context)
{
    assert(context);
    canvas = NULL;
}

void GraphicsContext_SetFont(void *context, const uint32_t *font)
{
    assert(context && font[0] == 7);
    fonts_set++;
}

uint32_t(rv_ui_stock_view)(uint32_t id)
{
    return id;
}

void GraphicsContext_SetColor(void *context, const uint8_t *rgba)
{
    assert(context && !rgba[0] && !rgba[1] && !rgba[2] && rgba[3] == 0xff);
}

void GraphicsContext_SetDrawMode(void *context, uint8_t mode)
{
    assert(context && mode == GraphicsDrawMode_Text);
}

int GraphicsContext_MeasureUtf8(void *context, const char *text)
{
    assert(context);
    return (int)strlen(text) * LETTER_WIDTH;
}

void GraphicsContext_SetTextPen(void *context, int x, int y)
{
    assert(context);
    pen_x = x;
    baseline = y;
}

void GraphicsContext_DrawUtf8(void *context, const char *text)
{
    int width = GraphicsContext_MeasureUtf8(context, text);
    int32_t bounds[4];
    memcpy(bounds, canvas + BMap_bounds, sizeof bounds);
    assert(baseline <= bounds[2] && baseline >= LETTER_HEIGHT && pen_x >= 0);
    assert(pen_x + width <= WIDTH && bounds[3] == WIDTH);
    for (int y = baseline - LETTER_HEIGHT; y < baseline; y++)
        memset(canvas + BMap_payload + (y * WIDTH + pen_x) * 4, 0, (size_t)width * 4);
    written = text;
}

/* The picture on the layer: the one block of that size. */
static const uint32_t *sheet(void)
{
    assert(SHOWN && big_block && SLOT(source) == (uint32_t)(uintptr_t)big_block);
    assert(SLOT(stride) == WIDTH * 4 && SLOT(format) == DisplayFormat_ARGB8888 << 8);
    assert(SLOT(size) == (WIDTH << 16 | HEIGHT) && !SLOT(position));
    assert(SLOT(line_words) == WIDTH && PIPE(DisplayPipe_order) == SCREEN_LAST);
    return big_block;
}

static uint32_t pixel(int x, int y)
{
    return sheet()[y * WIDTH + x];
}

static uint32_t brightness(uint32_t color)
{
    return (color >> 24) * (color & 0xff) / 255;
}

/* The extension's folder. The power can fail in the middle of a write. */
struct rv_file {
    char name[16];
    uint8_t data[SONGS * 8 + 64];
    uint32_t size, at;
    int open, mode;
};
static struct rv_file files[2];
static uint32_t writes[2], power_fails_at, written_at;
static int dead, files_refuse;
static uint32_t write_takes;

static struct rv_file *file_named(const char *name)
{
    for (int i = 0; i < 2; i++)
        if (!strcmp(files[i].name, name))
            return &files[i];
    return NULL;
}

static int disk_is_away(void)
{
    return App &&
           (DISK_MODE == DiskModeState_Entering || DISK_MODE == DiskModeState_Active ||
            DISK_MODE == DiskModeState_Reloading);
}

int(rv_file_open)(rv_extension_handle handle, const char *name, enum rv_file_mode mode,
                  struct rv_file **file)
{
    assert(handle && !disk_is_away() && AWAKE);
    *file = file_named(name);
    if (dead || files_refuse)
        return RV_NOT_FOUND;
    if (!*file) {
        if (mode == RV_FILE_READ)
            return RV_NOT_FOUND;
        *file = files[0].name[0] ? &files[1] : &files[0];
        assert(!(*file)->name[0]);
        strcpy((*file)->name, name);
    }
    assert(!(*file)->open);
    (*file)->open = 1;
    (*file)->at = 0;
    (*file)->mode = mode;
    return RV_OK;
}

int(rv_file_read)(rv_extension_handle handle, struct rv_file *file, void *out,
                  uint32_t bytes, uint32_t *got)
{
    assert(handle && file->open && file->mode == RV_FILE_READ);
    *got = bytes < file->size - file->at ? bytes : file->size - file->at;
    memcpy(out, file->data + file->at, *got);
    file->at += *got;
    return RV_OK;
}

/* Over what is there: a longer file keeps its end. */
int(rv_file_write)(rv_extension_handle handle, struct rv_file *file, const void *data,
                   uint32_t bytes)
{
    assert(handle && file->open && file->mode == RV_FILE_WRITE && held);
    assert(file->at + bytes <= sizeof file->data);
    if (dead)
        return RV_NOT_FOUND;
    if (power_fails_at && !--power_fails_at) {
        dead = 1;
        bytes /= 2;
    }
    slow_writes += now - held_since < 400;
    /* The spinner would stand still. */
    assert(!SHOWN || SLOT(source) != (uint32_t)(uintptr_t)big_block);
    for (uint32_t ms = 0; ms < write_takes; ms += STEP)
        step();
    memcpy(file->data + file->at, data, bytes);
    file->at += bytes;
    file->size = file->at > file->size ? file->at : file->size;
    writes[file - files]++;
    written_at = now;
    return dead ? RV_NOT_FOUND : RV_OK;
}

void(rv_file_close)(rv_extension_handle handle, struct rv_file *file)
{
    assert(handle && file->open);
    file->open = 0;
}

static uint32_t small_writes(void)
{
    struct rv_file *file = file_named("place.bin");
    return file ? writes[file - files] : 0;
}

static uint32_t large_writes(void)
{
    struct rv_file *file = file_named("queue.bin");
    return file ? writes[file - files] : 0;
}

/* The audio chip. A reset, or a cut of its power, while it is on makes a noise. */
static int chip_is_off, chip_calls;
static uint32_t chip_since;

int AudioCodec_SetPowerMode(uint32_t mode)
{
    assert(mode == ChipPower_Down || mode == ChipPower_Up);
    assert(chip_is_off == (mode == ChipPower_Up)); /* as the OS does it, in turns */
    if (mode == ChipPower_Down) {
        assert(STATE != PLAYING && now >= silent_from); /* nothing to cut off */
        for (uint32_t ms = 0; ms < 150; ms += STEP)
            step();
    }
    chip_is_off = mode == ChipPower_Down;
    chip_since = now;
    chip_calls++;
    return 0;
}

/* The supply of the dock, which makes a noise when it is cut off or goes down too fast. */
static uint32_t dock, dock_since, dock_step, fall_began, fall_ended;

void PMU_SetHcldo(uint32_t millivolts)
{
    assert(chip_is_off && millivolts >= 900 && millivolts < dock);
    assert(dock - millivolts <= dock_step && now - dock_since >= 95);
    if (dock == 3300)
        fall_began = now;
    fall_ended = now;
    dock = millivolts;
    dock_since = now;
}

int Accessory_SetPowerMode(int state)
{
    assert(state == 1 || state == 2);
    assert(state == 2 || (dock == 900 && now - dock_since >= 1900));
    dock = state == 2 ? 3300 : 0;
    dock_since = now;
    return 0;
}

/* A restart from the menu: Apple's save of everything, and the reset. */
static int saves, flushes, resets, posts, shutdowns;

void System_SaveAll(void *of)
{
    assert(of == browser && held && now - held_since >= 400 && !locked);
    assert(STATE == PLAYING ? !SHOWN : 1); /* the spinner would stand still */
    for (uint32_t ms = 0; ms < 300; ms += STEP)
        step();
    saves++;
}

void *VolumeAccess_Init(void *access, uint32_t index)
{
    assert(access && !index);
    return access;
}

void *VolumeAccess_Destroy(void *access)
{
    return access;
}

static int flush(void *volume)
{
    assert(volume && held);
    flushes++;
    return 0;
}

void *FileVolumeRef_GetFileSystem(void *ref, int one)
{
    static void *methods[FatVolume_flush_method / sizeof(void *) + 1];
    static void *volume = methods;
    assert(ref && one == 1);
    *(int (**)(void *))((uint8_t *)methods + FatVolume_flush_method) = flush;
    return &volume;
}

void TaskMessage_PostKind4(void)
{
    posts++;
}

/* On the iPod it does not come back from here. */
void ResetSocAndWait(void)
{
    if (resets)
        return;
    assert(saves == 1 && flushes == 1 && posts == 1 && chip_is_off && SHOWN);
    assert(!dock || timers_fail_from >= 0 || (!dock_step && dock == 3300));
    resets++;
}

/* Stops the disk and turns the iPod off. It does not come back either. */
void Hibernate_Enter(int power_off)
{
    if (shutdowns)
        return;
    assert(power_off == 1 && held); /* 0 would be deep sleep */
    assert(saves == 1 && flushes == 1 && !posts && chip_is_off && SHOWN);
    assert(!dock || timers_fail_from >= 0 || (!dock_step && dock == 3300));
    shutdowns++;
}

/* The buttons on their way to the menus. A button that goes down is ignored, and so is
 * letting it go, within a tenth of a second after another one. For the others there is one
 * timer, and the last one down has it. The menus act on a button that is held and on one
 * that is let go; some screens do on one that goes down. Except for Previous and Next, a
 * button that was held is let go without a message. */
enum { IGNORED_WITHIN = 100, HELD_AFTER = 500 };

enum key_state { KEY_UP, KEY_DOWN, KEY_HELD };

static const struct {
    uint32_t button, code;
    char name;
} keys[] = {
    {WheelButton_Center, UIKey_Center, 'c'},     {WheelButton_Next, UIKey_Next, 'n'},
    {WheelButton_Previous, UIKey_Previous, 'p'}, {WheelButton_Play, UIKey_Play, 'y'},
    {WheelButton_Menu, UIKey_Menu, 'm'},
};

static enum key_state key_states[COUNT(keys)];
static uint8_t ignored[COUNT(keys)];
static uint32_t last_code, last_down; /* that was not ignored */
static int timed;                     /* the button the timer is for, or -1 */
static uint32_t timed_since;
static char actions[32]; /* let go as "c", held as "C" */
static uint32_t presses; /* that the menus know of */
static int in_a_game;    /* which gets each button as "+c" and "-c", and no timer */

/* Apple's, without a message. */
void Input_ReleaseAllKeys(void)
{
    memset(key_states, 0, sizeof key_states);
    timed = -1;
}

/* Apple's filter. */
static int counts(uint32_t key, int down)
{
    uint32_t code = keys[key].code;
    if (!down) {
        int before = ignored[key];
        ignored[key] = 0;
        return !before;
    }
    if (now - last_down >= IGNORED_WITHIN) {
        last_code = code;
        last_down = now;
        return 1;
    }
    ignored[key] = code != last_code;
    return code == last_code;
}

static const char *acted(void)
{
    static char last[sizeof actions];
    memcpy(last, actions, sizeof last);
    memset(actions, 0, sizeof actions);
    presses = 0;
    return last;
}

/* The extension. */
static const char *path;
static void *module;
static const char *on_ipod; /* the songs */

/* The iPod starts. Only the files are left of what was, and the power may have
 * gone at any time before. */
static void start_ipod(void)
{
    if (module)
        dlclose(module);
    extension = NULL;
    memset(player, 0, sizeof player);
    memset(app, 0, sizeof app);
    memset(MeCCAPlayer_state, 0, sizeof MeCCAPlayer_state);
    memset(timers, 0, sizeof timers);
    memset(&mixer, 0, sizeof mixer);
    memset(WheelState, 0, sizeof WheelState);
    Input_ReleaseAllKeys();
    memset(ignored, 0, sizeof ignored);
    last_down = -1000u;
    acted();
    mixer.level = mixer.before = mixer.master = FULL;
    DISK_MODE = DiskModeState_Idle;
    PLACE = -1;
    AWAKE = IN_USE = 1;
    charge = 200;
    plugged_in = 0;
    memset((void *)DISPLAY_PIPE_BASE, 0, 4096);
    PIPE(DisplayPipe_control) = APPLES_LAYERS;
    PIPE(DisplayPipe_order) = SCREEN_FIRST;
    dock = 3300;
    dock_since = 0;
    frames = no_font = icons_asked = 0;
    chip_is_off = chip_calls = saves = flushes = resets = posts = shutdowns = 0;
    written = NULL;
    now = began = started_at = old_position = paused_at = silent_from = 0;
    sound_after = 300;
    position_step = 23;
    starts = announced = source_set = prepared_dropped = 0;
    timers_fail_from = -1;
    timers_started = locked = string_caches = video = library_is_loading = 0;
    allocations = allocation_fails_at = append_fails_at = blocks = 0;
    big_blocks_fail = 0;
    held_until = -100000u;
    held = holds = slow_writes = dead = power_fails_at = files_refuse = 0;
    files[0].open = files[1].open = 0;
    write_takes = 0;
    listen();
    module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!module)
        fprintf(stderr, "%s\n", dlerror());
    const struct rv_descriptor *(*entry)(rv_extension_handle) =
        (const struct rv_descriptor *(*)(rv_extension_handle))dlsym(module,
                                                                    "rv_module_entry");
    /* The extension starts long before the application and the library. */
    App = NULL;
    extension = entry((rv_extension_handle)player);
    extension->setting_changed(RV_SETTING_KEY_ALL);
    run(3 * SECOND);
    assert(!starts && !holds);
    App = app;
    library(on_ipod);
}

/* The time until a saved song is back, without a sound. */
static void restart(void)
{
    start_ipod();
    run(5 * SECOND);
    assert(!loudest && mixer.level == FULL && !held && !blocks && !chip_calls);
    assert(dock == 3300);
}

static void fresh(const char *letters)
{
    memset(files, 0, sizeof files);
    memset(writes, 0, sizeof writes);
    memset(stored, -1, sizeof stored);
    dock_step = 300;
    on_ipod = letters;
    start_ipod();
    run(5 * SECOND);
    assert(!starts && !held && !small_writes());
    holds = 0;
}

/* A song that has been playing since `ms` ago. */
static void play(const char *letters, uint32_t shuffle, int place, uint32_t ms)
{
    queue(letters, shuffle, place);
    began = now - sound_after;
    started_at = 0;
    if (ms)
        run(ms);
}

static void pause_music(void)
{
    locked++;
    MediaPlayer_Pause(player);
    locked--;
}

/* As the power controller does it, when Play is held or nobody has used the iPod: it
 * pauses the music and sleeps, but waits a second as long as somebody holds the
 * storage. Returns the position. */
static uint32_t fall_asleep(void)
{
    uint32_t (*handler)(const void *) =
        (uint32_t(*)(const void *))handler_at(RV_RAW_SITE(0));
    for (int tries = 0;; tries++) {
        uint32_t before = passed_on;
        IN_USE = 0;
        assert(handler(apple) == 0x1234 && passed_on == before + 1);
        pause_music();
        if (now - held_until >= 1000 && !held)
            break;
        assert(tries < 1);
        run(SECOND);
    }
    AWAKE = 0;
    slow_writes = 0; /* nobody minds one there */
    return paused_at;
}

static void wake_up(void)
{
    AWAKE = IN_USE = 1;
}

static void press(uint32_t buttons, uint32_t ms)
{
    BUTTONS = buttons;
    run(ms);
}

/* The filter, and what the extension makes of it. */
static int button_counts(uint32_t key, int down)
{
    uint32_t (*handler)(uint32_t, uint32_t, const void *) =
        (uint32_t(*)(uint32_t, uint32_t, const void *))find_handler(RV_RAW_SITE(1));
    if (!handler)
        return counts(key, down);
    uint32_t before = passed_on, flag = down ? keys[key].button : 0;
    uint32_t result = handler(keys[key].code, flag, apple);
    if (passed_on == before) {
        assert(!result);
        return 0;
    }
    assert(passed_on == before + 1 && (!result || result == 0x1234));
    assert(passed[0] == keys[key].code && passed[1] == flag);
    return counts(key, down) && result;
}

static void act(char name)
{
    size_t length = strlen(actions);
    assert(length + 1 < sizeof actions);
    actions[length] = name;
}

/* What the wheel's interrupt and its task do, and then `ms` pass. */
static void hold_down(uint32_t buttons, uint32_t ms)
{
    uint32_t changed = BUTTONS ^ buttons;
    BUTTONS = buttons;
    for (uint32_t i = 0; i < COUNT(keys); i++) {
        int down = (buttons & keys[i].button) != 0;
        if (!(changed & keys[i].button) || !button_counts(i, down))
            continue;
        if (in_a_game) {
            act(down ? '+' : '-');
            act(keys[i].name);
        } else if (down) {
            key_states[i] = KEY_DOWN;
            timed = (int)i;
            timed_since = now;
            presses++;
        } else if (key_states[i]) {
            int seeks = keys[i].code == UIKey_Next || keys[i].code == UIKey_Previous;
            if (key_states[i] == KEY_DOWN || seeks)
                act(keys[i].name);
            key_states[i] = KEY_UP;
            timed = timed == (int)i ? -1 : timed;
        }
    }
    for (uint32_t end = now + ms; now < end;) {
        run(STEP);
        if (timed < 0 || now - timed_since < HELD_AFTER)
            continue;
        key_states[timed] = KEY_HELD;
        act((char)(keys[timed].name - 'a' + 'A'));
        timed = -1;
    }
}

/* Menu and Center, held for as long as the iPod takes to restart. */
static void restart_by_buttons(void)
{
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    restart();
}

static void assert_back(int place, const char *order)
{
    assert(starts == 1 && STATE == PAUSED && PLACE == place && !paused_unheard);
    assert(!strcmp(playing_order(), order));
}

/* What is saved is where the music begins to fade. */
static void test_a_restart_with_the_buttons(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED);
    uint32_t heard_until = paused_at, saved = written_at;
    assert(heard_until >= 83 * SECOND && heard_until <= 84600);
    run(5 * SECOND);
    /* The iPod can go at any time from here on, so nothing more is written. */
    assert(written_at == saved && !held && !slow_writes);
    assert(small_writes() == 1 && large_writes() == 1);
    restart();
    assert_back(2, "abcdef");
    assert(started_at < heard_until && heard_until - started_at <= 600);
    /* It stays there until Play. */
    run(HOUR / 60);
    assert(STATE == PAUSED && starts == 1);
}

/* The song comes back once, and only after the buttons. */
static void test_a_restart_without_the_buttons(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 100 * SECOND);
    pause_music();
    run(HOUR);
    assert(!small_writes() && !large_writes() && !holds);
    restart();
    assert(!starts && !CURRENT);

    play("abcdef", 0, 2, 100 * SECOND);
    restart_by_buttons();
    assert_back(2, "abcdef");
    uint32_t before = small_writes();
    run(HOUR);
    assert(small_writes() == before);
    restart();
    assert(!starts && !CURRENT);

    /* Paused as it came back, for the next restart with the buttons. */
    play("abcdef", 0, 2, 100 * SECOND);
    restart_by_buttons();
    uint32_t position = started_at;
    restart_by_buttons();
    assert_back(2, "abcdef");
    assert(started_at >= position && started_at - position < 400);

    /* Let go before the restart, it is not there for a later one. */
    fresh("abcdef");
    play("abcdef", 0, 2, 100 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
    press(0, 3 * SECOND);
    assert(!held && !slow_writes);
    restart();
    assert(!starts && !CURRENT);
}

/* The music goes down before it pauses, and nothing of that stays. */
static void test_the_fade_before_a_restart(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    listen();
    uint32_t down = now;
    while (STATE == PLAYING) {
        uint32_t level = mixer.level;
        run(STEP);
        assert(mixer.level <= level && now - down < 1600);
    }
    assert(loudest == FULL && !mixer.level && largest_jump <= FULL / 10);
    listen();
    run(400);
    assert(!loudest); /* what the output still has */
    run(SECOND);
    assert(mixer.level == FULL && !mixer.ramping && !mixer.starting && !held);

    /* The storage may take its time for the save before it. */
    for (uint32_t ms = 50; ms <= 1500; ms += 50) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        write_takes = ms;
        BUTTONS = WheelButton_Menu | WheelButton_Center;
        listen();
        while (STATE == PLAYING)
            run(STEP);
        assert(loudest == FULL && !mixer.level && largest_jump <= FULL / 10);
        listen();
        run(400);
        assert(!loudest);
        run(SECOND);
        assert(mixer.level == FULL && timers_running() == 3); /* spinner and dock */
    }

    /* Let go in the middle of it, the music pauses all the same. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (mixer.level == FULL)
        run(STEP);
    press(0, 2 * SECOND);
    assert(STATE == PAUSED && mixer.level == FULL && !held);
    restart();
    assert(!starts);

    /* A computer comes in the middle of it. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (mixer.level == FULL)
        run(STEP);
    BUTTONS = 0;
    give_disk();
    assert(mixer.level == FULL && !held);
    take_disk_back();
    play("abcdef", 0, 2, 10 * SECOND);
    assert(STATE == PLAYING && mixer.level == FULL && !held);

    /* A computer comes in the middle of it, and there was no music at all. */
    fresh("abcdef");
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (!mixer.starting)
        run(STEP);
    BUTTONS = 0;
    DISK_MODE = DiskModeState_Requested;
    run(SECOND);
    take_disk_back();
    play("abcdef", 0, 2, 10 * SECOND);
    assert(STATE == PLAYING && mixer.level == FULL);

    /* A game has the level of the music. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    game_starts();
    run(SECOND);
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED && mixer.level == GAME_LEVEL);
    game_ends();
    run(2 * SECOND);
    assert(mixer.before == FULL);
}

/* The screen darkens with the music, and a spinner turns until the iPod restarts. */
static void test_the_screen_before_a_restart(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    assert(!frames);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (mixer.level == FULL && !mixer.starting)
        run(STEP);
    run(60);
    uint32_t first = pixel(0, 0) >> 24;
    assert(first && first < DARK / 2);
    uint32_t begun = now;
    for (uint32_t last = first; last < DARK; last = pixel(0, 0) >> 24) {
        run(50);
        assert(pixel(0, 0) >> 24 >= last && now - begun < 500);
    }
    run(SECOND);
    /* Even everywhere but in the middle, and there it is brighter. */
    uint32_t brightest = 0, darkest = 255, lit = 0;
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            if (y >= TEXT_TOP && y < TEXT_BOTTOM)
                continue;
            if (x < 140 || x > 179 || y < 100 || y > 139) {
                assert(pixel(x, y) == (uint32_t)DARK << 24);
                continue;
            }
            uint32_t light = brightness(pixel(x, y));
            brightest = light > brightest ? light : brightest;
            darkest = light < darkest ? light : darkest;
            lit += light > 0;
        }
    assert(brightest == 255 && !darkest && lit > 300 && lit < 1100);
    /* The bright spoke goes round in about a second. */
    uint32_t turns = 0, last = 0;
    for (int i = 0; i < 240; i++) {
        uint32_t light = brightness(pixel(159, 105));
        turns += light == 255 && last != 255;
        last = light;
        run(STEP);
        assert(!i || frames > 10);
    }
    assert(turns == 2);
    /* Apple's layers are as they were, and a slide that takes this one is soon over. */
    assert(PIPE(DisplayPipe_control) == (APPLES_LAYERS | DisplayLayerEnable_Layer3));
    PIPE(DisplayPipe_control) = APPLES_LAYERS;
    PIPE(DisplayPipe_order) = 0x0503;
    SLOT(source) = 0x9000000;
    SLOT(position) = 7;
    run(100);
    sheet();
    /* Without the restart it goes away, and its memory too. */
    press(0, SECOND);
    assert(PIPE(DisplayPipe_control) == APPLES_LAYERS && !blocks);
    assert(PIPE(DisplayPipe_order) == 0x0503); /* what the slide had set */
    int before = frames;
    run(10 * SECOND);
    assert(frames == before && timers_running() == 1);

    /* The next time it begins again, and a slide that has the layer at the end keeps it. */
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (!SHOWN)
        run(STEP);
    assert(pixel(0, 0) >> 24 == first);
    run(2 * SECOND);
    sheet();
    BUTTONS = 0;
    /* It comes between two turns of the spinner. */
    for (struct rv_timer *timer = timers; timer < timers + 4; timer++)
        timer->due += timer->live && timer->period == 50 ? 20 : 0;
    for (int i = 0; i < 100 && blocks; i++) {
        SLOT(source) = 0x9000000;
        run(STEP);
    }
    assert(SHOWN && !blocks && PIPE(DisplayPipe_order) == 0x0503);

    /* Apple's own order may be the same one. */
    run(SECOND);
    PIPE(DisplayPipe_control) = APPLES_LAYERS;
    PIPE(DisplayPipe_order) = SCREEN_LAST;
    press(WheelButton_Menu | WheelButton_Center, 2 * SECOND);
    sheet();
    press(0, SECOND);
    assert(!SHOWN && PIPE(DisplayPipe_order) == SCREEN_LAST);
}

/* How much of the screen the text takes; it is white and in the middle. */
static uint32_t text_width(void)
{
    int left = WIDTH, right = 0;
    for (int y = TEXT_TOP; y < TEXT_BOTTOM; y++)
        for (int x = 0; x < WIDTH; x++)
            if (pixel(x, y) != (uint32_t)DARK << 24) {
                assert(pixel(x, y) == 0xffffffff);
                left = x < left ? x : left;
                right = x > right ? x : right;
            }
    assert(!right || (left + right) / 2 == WIDTH / 2 - 1 ||
           (left + right) / 2 == WIDTH / 2);
    return right ? (uint32_t)(right - left + 1) : 0;
}

static void test_the_text(void)
{
    static const char text[] = "Keep holding…";
    for (int with_song = 0; with_song < 2; with_song++) {
        fresh("abcdef");
        if (with_song)
            play("abcdef", 0, 2, 83 * SECOND);
        BUTTONS = WheelButton_Menu | WheelButton_Center;
        while (!SHOWN)
            run(STEP);
        assert(!strcmp(written, text));
        for (int i = 0; i < 5; i++) {
            run(SECOND);
            assert(text_width() == (sizeof text - 1) * LETTER_WIDTH);
        }
        press(0, SECOND);
        assert(!SHOWN && !blocks);
    }
    /* The spinner turns without the font, and without memory for the text. */
    for (int font = 0; font < 2; font++) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        if (font)
            allocation_fails_at = allocations + 3; /* the queue, the sheet, the text */
        else
            no_font = 1;
        press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
        assert(!written && !text_width() && STATE == PAUSED);
        press(0, SECOND);
        assert(!blocks);
    }
}

static void test_the_screen_is_given_back(void)
{
    enum { COMPUTER, UNLOAD, WAYS };

    for (int way = 0; way < WAYS; way++) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        press(WheelButton_Menu | WheelButton_Center, 1200);
        sheet();
        if (way == COMPUTER) {
            give_disk();
        } else {
            extension->unload();
        }
        assert(PIPE(DisplayPipe_control) == APPLES_LAYERS);
        assert(PIPE(DisplayPipe_order) == SCREEN_FIRST);
        assert(way == UNLOAD || !blocks);
    }
    /* Without memory for it, the rest works. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    big_blocks_fail = 1;
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED && !SHOWN);
    run(SECOND);
    assert(!blocks);
    restart();
    assert_back(2, "abcdef");
    /* The same without a timer. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    timers_fail_from = timers_started;
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED && !SHOWN);
    run(SECOND);
    assert(!blocks);
    /* Without a new one for the fade the music still pauses. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    timers_fail_from = timers_started + 1;
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED && SHOWN);
    press(0, SECOND);
    assert(!blocks && mixer.level == FULL);
}

static void test_buttons_that_do_not_restart(void)
{
    static const uint32_t others[] = {WheelButton_Menu, WheelButton_Center,
                                      WheelButton_Menu | WheelButton_Play,
                                      WheelButton_Center | WheelButton_Next};
    fresh("abcdef");
    play("abcdef", 0, 2, 20 * SECOND);
    uint32_t before = small_writes();
    for (uint32_t i = 0; i < COUNT(others); i++)
        press(others[i], 6 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 300);
    press(0, 5 * SECOND);
    assert(STATE == PLAYING && small_writes() == before && !held);
    /* Let go before the restart, the music stays paused. */
    press(WheelButton_Menu | WheelButton_Center, 2 * SECOND);
    press(0, 10 * SECOND);
    assert(STATE == PAUSED && !held);
    /* The next time counts again. */
    STATE = PLAYING;
    began = now;
    run(5 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED);
}

/* Neither Menu nor Center does what it does alone, while both of them are down and when
 * they are let go. */
static void test_the_buttons_do_nothing_else(void)
{
    enum { M = WheelButton_Menu, C = WheelButton_Center };

    static const uint32_t firsts[] = {M, C, M | C};

    fresh("abcdef");
    for (uint32_t first = 0; first < COUNT(firsts); first++)
        for (uint32_t apart = STEP; apart < HELD_AFTER; apart += 50)
            for (uint32_t last = 0; last < COUNT(firsts); last++)
                for (uint32_t both = 100; both <= 3100; both += 1000) {
                    hold_down(firsts[first], apart);
                    hold_down(M | C, both);
                    /* Some screens act on a button that goes down. */
                    assert(presses == (firsts[first] != (M | C)));
                    hold_down((M | C) & ~firsts[last], 700);
                    hold_down(0, 700);
                    const char *acts = acted();
                    if (*acts)
                        fprintf(stderr, "the menus did %s\n", acts);
                    assert(!*acts);
                }
    /* One of them again, while the other one is still down. */
    hold_down(M | C, 700);
    hold_down(M, 700);
    hold_down(M | C, 700);
    hold_down(0, 700);
    assert(!strcmp(acted(), ""));
    /* It saves the song all the same. */
    play("abcdef", 0, 2, 83 * SECOND);
    hold_down(M, 200);
    hold_down(M | C, 5 * SECOND);
    assert(STATE == PAUSED && small_writes() == 1 && !strcmp(acted(), ""));
    restart();
    assert_back(2, "abcdef");
}

static void test_the_buttons_alone(void)
{
    enum { M = WheelButton_Menu, C = WheelButton_Center, N = WheelButton_Next };

    static const struct {
        uint32_t first, then;
        const char *acts;
    } cases[] = {
        {M, 0, "m"},       {C, 0, "c"},
        {N, 0, "n"},       {WheelButton_Play, 0, "y"},
        {M, M, "M"},       {C, C, "C"},
        {N, N, "Nn"},      {M, M | WheelButton_Play, "Ym"},
        {C, C | N, "Ncn"}, {M | N, M | N, "Nn"},
    };

    fresh("abcdef");
    for (int again = 0; again < 2; again++)
        for (uint32_t i = 0; i < COUNT(cases); i++) {
            hold_down(cases[i].first, 200);
            hold_down(cases[i].then, 700);
            hold_down(0, 700);
            assert(!strcmp(acted(), cases[i].acts));
            /* After both of them as well. */
            hold_down(M | C, 700);
            hold_down(0, 700);
            assert(!strcmp(acted(), ""));
        }
    /* A song that is skipped through before does not go on doing so. */
    hold_down(N, 700);
    hold_down(N | M, 100);
    hold_down(N | M | C, 100);
    hold_down(M | C, 100);
    assert(strchr(acted(), 'n'));
    hold_down(0, 700);
    acted();
}

/* A game knows of the first button already. It does not get to know that either is let go,
 * which for Menu ends the game. */
static void test_the_buttons_in_a_game(void)
{
    enum { M = WheelButton_Menu, C = WheelButton_Center, N = WheelButton_Next };

    static const struct {
        uint32_t buttons;
        const char *acts;
    } firsts[] = {{M, "+m"}, {C, "+c"}, {M | C, ""}},
      alone[] = {{M, "+m-m"}, {C, "+c-c"}, {N, "+n-n"}};

    fresh("abcdef");
    in_a_game = 1;
    for (uint32_t first = 0; first < COUNT(firsts); first++)
        for (uint32_t apart = STEP; apart < 2 * HELD_AFTER; apart += 50)
            for (uint32_t last = 0; last < COUNT(firsts); last++) {
                hold_down(firsts[first].buttons, apart);
                hold_down(M | C, 700);
                hold_down((M | C) & ~firsts[last].buttons, 700);
                hold_down(0, 700);
                assert(!strcmp(acted(), firsts[first].acts));
                for (uint32_t i = 0; i < COUNT(alone); i++) {
                    hold_down(alone[i].buttons, 200);
                    hold_down(0, 200);
                    assert(!strcmp(acted(), alone[i].acts));
                }
            }
    /* Menu went down too soon after Next to count, and does the next time. */
    hold_down(N, 50);
    hold_down(N | M, 200);
    hold_down(M, 200);
    hold_down(M | C, 700);
    hold_down(0, 700);
    assert(!strcmp(acted(), "+n-n"));
    hold_down(M, 200);
    hold_down(0, 200);
    assert(!strcmp(acted(), "+m-m"));
    /* Next while both are down is a button of its own. */
    hold_down(M | C, 200);
    hold_down(M | C | N, 200);
    hold_down(M | C, 200);
    hold_down(0, 200);
    assert(!strcmp(acted(), "+n-n"));
    /* The hold switch hides that they are let go. */
    hold_down(M | C, 700);
    press(0, 700);
    hold_down(M, 200);
    hold_down(0, 200);
    assert(!strcmp(acted(), "+m-m"));
    in_a_game = 0;
}

/* An iPod that sleeps until its battery is empty has the song at the next start, and
 * one that is used again has not. */
static void test_sleep(void)
{
    for (int paused = 0; paused < 2; paused++) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        if (paused)
            pause_music();
        assert(!small_writes());
        uint32_t position = fall_asleep();
        assert(small_writes() == 1 && !held && !blocks);
        now += 100 * HOUR;
        restart();
        assert_back(2, "abcdef");
        assert(started_at == position);
    }
    /* Awake again: the song of yesterday is gone a second later. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    fall_asleep();
    now += 10 * HOUR;
    wake_up();
    run(1100);
    assert(small_writes() == 2 && !held && !slow_writes);
    run(HOUR);
    assert(small_writes() == 2);
    restart();
    assert(!starts);

    /* It wakes for a moment without anybody, as it does before deep sleep. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    fall_asleep();
    run(3 * SECOND);
    assert(small_writes() == 1);
    /* The next sleep saves again. */
    wake_up();
    run(2 * SECOND);
    STATE = PLAYING;
    began = now;
    started_at = 100 * SECOND;
    run(10 * SECOND);
    uint32_t position = fall_asleep();
    assert(small_writes() == 3 && large_writes() == 1);
    restart();
    assert_back(2, "abcdef");
    assert(started_at == position);

    /* Without a song there is nothing to save, nor anything older. */
    fresh("abcdef");
    fall_asleep();
    assert(!small_writes());
    restart();
    assert(!starts);
}

/* Somebody uses the iPod in the second before it sleeps. */
static void test_a_sleep_that_does_not_come(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    uint32_t (*handler)(const void *) =
        (uint32_t(*)(const void *))handler_at(RV_RAW_SITE(0));
    IN_USE = 0;
    handler(apple);
    run(600);
    IN_USE = 1;
    run(1100);
    assert(small_writes() == 2 && !held);
    restart();
    assert(!starts);
}

/* The battery runs empty while the music plays. */
static void test_the_last_of_the_battery(void)
{
    fresh("abcdef");
    songs[2].length = 10 * HOUR;
    play("abcdef", 0, 2, HOUR);
    assert(!small_writes() && !holds);
    charge = 5;
    run(HOUR);
    assert(small_writes() >= 11 && small_writes() <= 13 && large_writes() == 1);
    assert(!held && !slow_writes);
    run(4 * MINUTE);
    uint32_t position = 2 * HOUR + 4 * MINUTE;
    start_ipod();
    songs[2].length = 10 * HOUR;
    run(5 * SECOND);
    assert_back(2, "abcdef");
    assert(position - started_at <= 5 * MINUTE + SECOND && started_at < position);

    /* Not while it is paused, nor on a cable. */
    fresh("abcdef");
    play("abcdef", 0, 2, MINUTE);
    pause_music();
    charge = 5;
    run(HOUR);
    STATE = PLAYING;
    plugged_in = 1;
    run(HOUR);
    assert(!small_writes());

    /* Charged again, the song is gone. */
    fresh("abcdef");
    songs[2].length = 10 * HOUR;
    play("abcdef", 0, 2, MINUTE);
    charge = 5;
    run(6 * MINUTE);
    assert(small_writes() == 1);
    plugged_in = 1;
    run(6 * MINUTE);
    assert(small_writes() == 2);
    plugged_in = 0;
    charge = 100;
    run(HOUR);
    assert(small_writes() == 2);
    restart();
    assert(!starts);

    /* A battery that cannot be read is not an empty one. */
    fresh("abcdef");
    play("abcdef", 0, 2, MINUTE);
    charge = 257;
    run(HOUR);
    assert(!small_writes());
    /* The queue has ended since. */
    fresh("abcdef");
    songs[2].length = 10 * HOUR;
    play("abcdef", 0, 2, MINUTE);
    charge = 5;
    run(6 * MINUTE);
    stop_music();
    fall_asleep();
    restart();
    assert(!starts);
}

static void choose_restart(void);

static void test_the_time_between_saves(void)
{
    static const struct {
        const char *label;
        uint32_t minutes;
    } times[] = {{"1 min", 1},   {"2 min", 2},   {"5 min", 5},
                 {"10 min", 10}, {"15 min", 15}, {"30 min", 30}};
    const struct rv_setting *s = setting("Autosave");
    assert(s->label_count == 7 &&
           !strcmp(rv_text(self, s->labels[s->fallback]), "5 min"));
    for (int i = 0; i < 6; i++) {
        fresh("abcdef");
        songs[2].length = 10 * HOUR;
        set("Autosave", times[i].label);
        play("abcdef", 0, 2, MINUTE);
        charge = 5;
        run(2 * HOUR);
        int expected = (int)(120 / times[i].minutes);
        assert(small_writes() >= (uint32_t)expected - 1 &&
               small_writes() <= (uint32_t)expected + 1 && !held);
    }
    /* A shorter time counts at once. */
    fresh("abcdef");
    songs[2].length = 10 * HOUR;
    set("Autosave", "30 min");
    play("abcdef", 0, 2, 20 * MINUTE);
    charge = 5;
    run(MINUTE);
    assert(!small_writes());
    set("Autosave", "1 min");
    run(MINUTE + SECOND);
    assert(small_writes() >= 1);
    /* Off: not any more, and what was saved is gone. */
    set("Autosave", "Off");
    uint32_t before = small_writes();
    run(2 * HOUR);
    assert(small_writes() == before + 1 && !held);
    restart();
    assert(!starts);
    /* The other reasons stay. */
    play("abcdef", 0, 2, 83 * SECOND);
    fall_asleep();
    restart();
    assert_back(2, "abcdef");
}

/* Without Resume Song nothing is saved, and the restart is as quiet. */
static void test_no_song_wanted(void)
{
    fresh("abcdef");
    set("Resume Song", "Off");
    songs[2].length = 10 * HOUR;
    play("abcdef", 0, 2, 83 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 7 * SECOND);
    assert(SHOWN && STATE == PAUSED && chip_is_off && !dock &&
           !strcmp(written, "Keep holding…"));
    press(0, 2 * SECOND);
    assert(!SHOWN && !chip_is_off && dock == 3300 && mixer.level == FULL);
    STATE = PLAYING;
    began = now;
    charge = 5;
    run(HOUR);
    fall_asleep();
    assert(!small_writes() && !large_writes() && !holds);
    wake_up();
    run(2 * SECOND);
    /* All the rest is still saved before a restart from the menu. */
    choose_restart();
    run(7 * SECOND);
    assert(resets == 1 && saves == 1 && !small_writes() && !large_writes());
    restart();
    assert(!starts && !CURRENT);

    /* Turned off, it forgets the song that is there. */
    fresh("abcdef");
    songs[2].length = 10 * HOUR;
    play("abcdef", 0, 2, MINUTE);
    charge = 5;
    run(6 * MINUTE);
    assert(small_writes() == 1);
    set("Resume Song", "Off");
    run(2 * SECOND);
    assert(small_writes() == 2 && !held && !slow_writes);
    set("Resume Song", "On");
    restart();
    assert(!starts);
    /* Even when the iPod has no time for that. */
    play("abcdef", 0, 2, MINUTE);
    charge = 5;
    run(6 * MINUTE);
    set("Resume Song", "Off");
    restart();
    assert(!starts && !CURRENT);
    set("Resume Song", "On");
    restart();
    assert(!starts && !CURRENT);
    /* And saves again once it is on. */
    play("abcdef", 0, 2, 83 * SECOND);
    restart_by_buttons();
    assert_back(2, "abcdef");
}

/* The OS waits for good if somebody wants the storage on an iPod that sleeps. */
static void test_no_hold_while_asleep(void)
{
    fresh("abcdef");
    play("abcdef", 0, 1, 14 * SECOND);
    AWAKE = 0;
    press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
    assert(!held && !small_writes());
    AWAKE = 1;
    run(1600);
    assert(small_writes() == 1);
}

static void test_shuffle(void)
{
    for (uint32_t mode = 1; mode <= 2; mode++) {
        fresh("abcdef");
        play("abcdef", mode, 3, 20 * SECOND);
        char order[SONGS + 1];
        strcpy(order, playing_order());
        assert(strcmp(order, "abcdef"));
        restart_by_buttons();
        assert_back(3, order);
        assert(list[MediaList_flags] & MediaListFlags_Shuffled);
        assert(!(list[MediaList_flags] & MediaListFlags_ShuffleAlbums) == (mode == 1));
    }
}

/* Another queue, longer or shorter, and the same one in another order. The larger file
 * is only written for another one. */
static void test_the_queue_changes(void)
{
    static const char *const queues[] = {"abcdef", "fa", "abcdefabcdef", "bacdef", "f"};
    fresh("abcdef");
    for (uint32_t i = 0; i < COUNT(queues); i++) {
        for (int again = 0; again < 2; again++) {
            play(queues[i], 0, 0, 20 * SECOND);
            restart_by_buttons();
            assert_back(0, queues[i]);
            assert(large_writes() == i + 1);
        }
    }
}

/* Nothing is written for a computer, nor while it has the disk. */
static void test_a_computer(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 95 * SECOND);
    give_disk();
    press(WheelButton_Menu | WheelButton_Center, 20 * SECOND);
    assert(!SHOWN && !holds);
    press(0, MINUTE);
    take_disk_back();
    run(5 * MINUTE);
    assert(!small_writes() && !holds && !blocks && !starts);
}

/* Somebody wants a restart, and a computer comes. */
static void test_the_disk_goes_during_a_save(void)
{
    fresh("abcdef");
    play("abcdef", 0, 2, 20 * SECOND);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (!held)
        run(STEP);
    BUTTONS = 0;
    give_disk();
    assert(!held && !small_writes());
}

static void test_songs_that_are_gone(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    on_ipod = "fdca";
    restart_by_buttons();
    assert_back(2, "acdf");

    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    on_ipod = "abcef";
    restart_by_buttons();
    assert(!starts && !CURRENT);
    /* That song is not looked for again. */
    on_ipod = "abcdef";
    restart();
    assert(!starts && !CURRENT);
}

static void test_a_song_chosen_first(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    play("cb", 0, 1, 20 * SECOND);
    assert(!starts && STATE == PLAYING && !strcmp(playing_order(), "cb"));
    restart_by_buttons();
    assert_back(1, "cb");
}

/* Longer than usual, the iPod reads its library, or a computer has the disk. */
static void test_a_slow_start(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    run(500);
    DISK_MODE = DiskModeState_Reloading;
    run(MINUTE);
    assert(!starts && !held);
    DISK_MODE = DiskModeState_Idle;
    PowerController_Instance = NULL;
    run(MINUTE);
    PowerController_Instance = power;
    library_is_loading = 1;
    run(MINUTE);
    library_is_loading = 0;
    run(500);
    assert(!starts); /* the menus come first */
    run(5 * SECOND);
    assert_back(3, "abcdef");
}

static void test_a_video(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    video = 1;
    restart_by_buttons();
    assert(!starts && !CURRENT && !small_writes());
}

static void test_the_settings_change(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    restart_by_buttons();
    assert_back(3, "abcdef");

    /* Reset All Settings while a song plays is no start. */
    STATE = PLAYING;
    began = now;
    extension->setting_changed(RV_SETTING_KEY_ALL);
    run(5 * SECOND);
    assert(starts == 1 && STATE == PLAYING && timers_running() == 1);
}

/* Each byte of the files, damaged, and files that are cut short. */
static void test_damaged_files(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    struct rv_file good[2];
    memcpy(good, files, sizeof good);
    for (int which = 0; which < 2; which++) {
        for (uint32_t i = 0; i < good[which].size; i++)
            for (int cut = 0; cut < 2; cut++) {
                memcpy(files, good, sizeof files);
                if (cut)
                    files[which].size = i;
                else
                    files[which].data[i] ^= 0x10;
                restart();
                assert(!starts && !CURRENT);
            }
        memcpy(files, good, sizeof files);
        memset(files[which].name, 0, sizeof files[which].name);
        files[which].size = 0;
        restart();
        assert(!starts && !CURRENT);
    }
    memcpy(files, good, sizeof files);
    restart();
    assert_back(3, "abcdef");
}

/* The power goes in the middle of a write: this song or none. */
static void test_the_power_fails(void)
{
    for (uint32_t write = 1; write <= 3; write++) {
        fresh("abcdef");
        play("abcdef", 0, 3, 95 * SECOND);
        restart_by_buttons();
        play("fcb", 0, 1, 95 * SECOND);
        power_fails_at = write;
        press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
        assert(dead == (write <= 2));
        restart();
        if (write <= 2)
            assert(!starts && !CURRENT);
        else
            assert_back(1, "fcb");
    }
}

/* A song that breaks the start must not do so at every start. */
static void test_a_restart_while_it_comes_back(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    while (!starts)
        run(STEP);
    restart();
    assert(!starts && !CURRENT);
}

/* Nothing that runs out leaves anything behind. */
static void test_nothing_to_work_with(void)
{
    for (uint32_t fails = 1; fails <= 4; fails++) {
        fresh("abcdef");
        play("abcdef", 0, 3, 95 * SECOND);
        press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
        start_ipod();
        allocation_fails_at = fails;
        run(5 * SECOND);
        assert((!starts) == (fails <= 3) && mixer.level == FULL && !blocks && !held);
    }
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    timers_fail_from = timers_started;
    run(5 * SECOND);
    assert(!starts && !blocks && !held && mixer.level == FULL);

    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    allocation_fails_at = allocations + 1; /* the queue */
    restart_by_buttons();
    assert(!starts);

    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    files_refuse = 1;
    press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
    assert(!held && STATE == PAUSED && !small_writes());
    press(0, 3 * SECOND);
    assert(!blocks);
    files_refuse = 0;
    restart_by_buttons();
    assert_back(3, "abcdef");
}

/* A song that never gets going must not leave the iPod silent. */
static void test_no_sound(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    sound_after = -1u / 2;
    run(MINUTE);
    assert(STATE == PAUSED && mixer.level == FULL && !loudest);
}

/* The computer comes while the song is on its way back. */
static void test_a_computer_at_the_start(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    while (!starts)
        run(STEP);
    give_disk();
    assert(mixer.level == FULL && !blocks && !held);
    run(MINUTE);
    take_disk_back();
    run(MINUTE);
    assert(!held && !blocks);
}

/* The clock starts again when the iPod wakes from deep sleep. */
static void test_deep_sleep(void)
{
    fresh("abcdef");
    play("abcdef", 0, 1, 40 * SECOND);
    pause_music();
    run(3 * SECOND);
    int before = timers_started;
    sleep_at(RV_SITE_Sleep_Request_call, 1);
    assert(timers_started == before + 1 && timers_running() == 1);
    STATE = PLAYING;
    began = now;
    started_at = paused_at;
    run(5 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 1600);
    assert(STATE == PAUSED);
    press(0, SECOND);

    /* The other setting is not the extension's business. */
    before = timers_started;
    extension->setting_changed(2);
    assert(timers_started == before && timers_running() == 1);
}

static void test_unload(void)
{
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    while (!starts)
        run(STEP);
    extension->unload();
    assert(mixer.level == FULL && !held);

    fresh("abcdef");
    play("abcdef", 0, 3, 0);
    BUTTONS = WheelButton_Menu | WheelButton_Center;
    while (!held)
        run(STEP);
    extension->unload();
    assert(!held);
}

/* While both buttons are down, and only then, the audio chip is off by the time the
 * hardware restarts the iPod. */
static void test_the_audio_chip(void)
{
    for (int song = 0; song < 3; song++) {
        fresh("abcdef");
        if (song)
            play("abcdef", 0, 2, 83 * SECOND);
        if (song == 2)
            pause_music();
        run(SECOND);
        press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
        assert(chip_is_off && chip_calls == 1 && dock < 3300);
        run(1500);
        assert(dock <= 900); /* the hardware does not wait much longer */
        run(1500);
        assert(chip_calls == 1 && !dock && timers_running() == 2);
        /* Let go after all: it is on again before anybody can press Play. */
        press(0, 600);
        assert(!chip_is_off && chip_calls == 2 && !SHOWN && dock == 3300);
        run(MINUTE);
        assert(chip_calls == 2);
    }
    /* At any time before, during and after the fade. */
    for (uint32_t ms = 50; ms < 7 * SECOND; ms += 50) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        BUTTONS = WheelButton_Menu | WheelButton_Center;
        for (uint32_t end = now + ms; now < end;) {
            run(STEP);
            assert(!held || !SHOWN); /* the storage is only needed before */
        }
        int calls = chip_calls;
        press(0, 1200);
        assert(!chip_is_off && !SHOWN && mixer.level == FULL && dock == 3300);
        run(5 * SECOND);
        assert(dock == 3300 && timers_running() == 1);
        assert(chip_calls == 2 * calls); /* and not at all for a short hold */
    }
    /* A computer, or the end of the extension. */
    for (int way = 0; way < 2; way++) {
        fresh("abcdef");
        press(WheelButton_Menu | WheelButton_Center, 3 * SECOND);
        assert(chip_is_off);
        if (way)
            extension->unload();
        else
            give_disk();
        assert(!chip_is_off && dock == 3300);
    }
}

static const struct rv_menu_entry *entry_in(int menu)
{
    for (uint32_t i = 0; i < extension->entry_count; i++)
        if (extension->entries[i].menus == RV_MENU_BIT(menu))
            return &extension->entries[i];
    assert(!"no such row");
}

static void choose_restart(void)
{
    struct rv_context ctx = {0};
    entry_in(RV_MENU_MAIN)->row.action(&ctx);
}

/* From no fall at all to one of three seconds, in steps of half a second. */
static void test_the_time_of_the_fall(void)
{
    static const char *const labels[] = {"Off", "0.5 s", "1 s", "1.5 s",
                                         "2 s", "2.5 s", "3 s"};
    for (uint32_t i = 0; i < 7; i++)
        for (int buttons = 0; buttons < 2; buttons++) {
            fresh("abcdef");
            const struct rv_setting *s = setting("Anti-Pop");
            assert(s->label_count == 7 && s->fallback == 2);
            set("Anti-Pop", labels[i]);
            dock_step = i == 1 ? 500 : i ? 300 : 0;
            play("abcdef", 0, 2, 83 * SECOND);
            fall_began = fall_ended = 0;
            uint32_t since = now;
            if (buttons)
                press(WheelButton_Menu | WheelButton_Center, 9 * SECOND);
            else
                choose_restart();
            while (!buttons && !resets)
                run(STEP);
            assert(chip_is_off && dock == (i ? 0 : 3300));
            assert(buttons ||
                   now - since < 5 * SECOND + i * 500 - (i ? 0 : 2 * SECOND));
            uint32_t took = fall_ended - fall_began;
            assert(i ? took + 100 >= i * 500 - 40 && took + 100 <= i * 500 + 40
                     : !took);
            if (buttons) {
                press(0, 2 * SECOND);
                assert(dock == 3300 && !chip_is_off && timers_running() == 1);
            }
        }
    /* Let go at any time of the longest one. */
    for (uint32_t ms = 1000; ms < 9 * SECOND; ms += 150) {
        fresh("abcdef");
        set("Anti-Pop", "3 s");
        play("abcdef", 0, 2, 83 * SECOND);
        press(WheelButton_Menu | WheelButton_Center, ms);
        press(0, 8 * SECOND);
        assert(dock == 3300 && !chip_is_off && !SHOWN && timers_running() == 1);
    }
}

/* Restart iPod does what the buttons do, without the text, and then restarts. */
static void test_a_restart_from_the_menu(void)
{
    for (int song = 0; song < 3; song++)
        for (uint32_t apart = 0; apart < 500; apart += 50) {
            fresh("abcdef");
            if (song)
                play("abcdef", 0, 2, 83 * SECOND);
            if (song == 2)
                pause_music();
            run(300 + apart);
            choose_restart();
            assert(held);
            uint32_t since = now;
            listen();
            while (!resets) {
                run(STEP);
                assert(now - since < 6 * SECOND);
                assert(mixer.level > FULL / 2 || SHOWN); /* it starts a tick later */
            }
            assert(STATE != PLAYING && !written && !slow_writes);
            if (song == 1)
                assert(loudest == FULL && largest_jump <= FULL / 10);
            assert(small_writes() == (uint32_t) !!song);
            run(5 * SECOND); /* it is the only one */
            assert(resets == 1 && saves == 1);
            restart();
            if (song)
                assert_back(2, "abcdef");
            else
                assert(!starts);
        }
}

static void choose_shutdown(void)
{
    struct rv_context ctx = {0};
    const struct rv_row *row = &extension->screens[0].list.rows[1];
    assert(!strcmp(rv_text(self, row->label), "Shut Down"));
    row->action(&ctx);
}

/* Shut Down is a restart whose other half comes when somebody turns the iPod on. */
static void test_a_shutdown(void)
{
    for (int song = 0; song < 3; song++) {
        fresh("abcdef");
        if (song)
            play("abcdef", 0, 2, 83 * SECOND);
        if (song == 2)
            pause_music();
        run(350);
        choose_shutdown();
        assert(held);
        uint32_t since = now;
        listen();
        while (!shutdowns) {
            run(STEP);
            assert(!resets && now - since < 6 * SECOND);
        }
        assert(STATE != PLAYING && !written && !slow_writes);
        if (song == 1)
            assert(loudest == FULL && largest_jump <= FULL / 10);
        run(5 * SECOND);
        assert(shutdowns == 1 && saves == 1 && !resets);
        restart();
        if (song)
            assert_back(2, "abcdef");
        else
            assert(!starts);
    }
    /* The first choice counts. */
    fresh("abcdef");
    choose_shutdown();
    run(200);
    choose_restart();
    run(7 * SECOND);
    assert(shutdowns == 1 && !resets);
    fresh("abcdef");
    choose_restart();
    run(200);
    choose_shutdown();
    run(7 * SECOND);
    assert(resets == 1 && !shutdowns);
    /* A computer gets the disk first, and it does not come later. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    choose_shutdown();
    run(2 * SECOND);
    give_disk();
    assert(!SHOWN && !chip_is_off && !held && dock == 3300);
    take_disk_back();
    run(10 * SECOND);
    assert(!shutdowns && !resets && !held);
}

static void test_a_restart_that_does_not_come(void)
{
    /* A computer gets the disk first. */
    for (uint32_t ms = 0; ms < 6 * SECOND; ms += 50) {
        fresh("abcdef");
        play("abcdef", 0, 2, 83 * SECOND);
        choose_restart();
        run(ms);
        if (resets)
            break;
        give_disk();
        assert(!SHOWN && !chip_is_off && !held && mixer.level == FULL && dock == 3300);
        take_disk_back();
        run(10 * SECOND);
        assert(!resets && !held);
    }
    /* Or has it already. */
    fresh("abcdef");
    give_disk();
    choose_restart();
    assert(!held);
    take_disk_back();
    run(5 * SECOND);
    assert(!resets && !held);
    /* After the buttons were held until all was quiet, and let go. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 7 * SECOND);
    press(0, 2 * SECOND);
    assert(dock == 3300 && !resets);
    choose_restart();
    run(7 * SECOND);
    assert(resets == 1 && !dock);
    /* Without a timer for the dock it restarts all the same. */
    fresh("abcdef");
    play("abcdef", 0, 2, 83 * SECOND);
    timers_fail_from = timers_started + 3;
    choose_restart();
    run(7 * SECOND);
    assert(resets == 1 && dock == 3300);
    /* Chosen while the song is on its way back: that comes first. */
    fresh("abcdef");
    play("abcdef", 0, 3, 95 * SECOND);
    press(WheelButton_Menu | WheelButton_Center, 6 * SECOND);
    start_ipod();
    while (!starts)
        run(STEP);
    choose_restart();
    run(7 * SECOND);
    assert(resets == 1);
    restart();
    assert_back(3, "abcdef");
}

static void test_the_menus(void)
{
    fresh("abcdef");
    const struct rv_menu_entry *entry = entry_in(RV_MENU_SETTINGS);
    const struct rv_menu_entry *home = entry_in(RV_MENU_MAIN);
    assert(extension->entry_count == 2 && extension->screen_count == 1);
    assert(entry->row.kind == RV_ROW_KIND_PUSH && home->row.kind == RV_ROW_KIND_ACTION);
    assert(
        !strcmp(rv_text(self, entry->row.label), rv_text(self, RV_TEXT_MANIFEST_NAME)));
    assert(!strcmp(rv_text(self, home->row.label), "Restart iPod"));
    assert(!strcmp(entry->pane->bitmap->asset, "settings-better-reboot"));
    assert(
        !strcmp(rv_text(self, entry->pane->caption), "Fades Out and Keeps Your Song"));
    assert(!strcmp(home->pane->bitmap->asset, "home"));
    assert(!strcmp(rv_text(self, home->pane->caption), "Restart Immediately"));

    /* The page: the restart itself, which is that of the home row, and the options. */
    const struct rv_screen *page = extension->screens;
    assert(page->kind == RV_SCREEN_KIND_LIST && !strcmp(page->id, entry->row.screen));
    assert(page->title == entry->row.label);
    assert(page->layout == RV_LAYOUT_SPLIT && page->list.count == 5);
    static const char *const names[] = {"Restart Now", "Shut Down", "Resume Song",
                                        "Autosave", "Anti-Pop"};
    /* What each one does, beside it. */
    static const char *const captions[] = {"Saves Everything, Fades Out and Restarts",
                                           "Saves Everything and Turns the iPod Off",
                                           "Brings Your Song Back After a Restart",
                                           "Saves the Song This Often on Low Battery",
                                           "Fades Out Dock Power to Prevent Pops"};
    static const char *const icons[] = {"settings-better-reboot", "settings-shut-down",
                                        "settings-resume-song", "settings-autosave",
                                        "settings-anti-pop"};
    for (int i = 0; i < 5; i++) {
        const struct rv_pane *pane = &page->list.panes[i];
        assert(!strcmp(rv_text(self, page->list.rows[i].label), names[i]));
        assert(!strcmp(rv_text(self, pane->caption), captions[i]));
        assert(!strcmp(pane->bitmap->asset, icons[i]));
    }
    /* And beside the minutes, when they are chosen. */
    const struct rv_setting *autosave = setting("Autosave");
    assert(!strcmp(rv_text(self, autosave->captions[0]), "Not Saved on Low Battery"));
    for (uint32_t i = 1; i < autosave->label_count; i++)
        assert(!strcmp(rv_text(self, autosave->captions[i]), captions[3]));
    assert(page->list.rows[0].kind == RV_ROW_KIND_ACTION);
    assert(home->row.action && page->list.rows[0].action == home->row.action);
    assert(page->list.rows[1].kind == RV_ROW_KIND_ACTION);
    assert(page->list.rows[1].action != home->row.action);
    const struct rv_setting *resume = setting("Resume Song");
    assert(resume->type == RV_SETTING_TYPE_BOOL && resume->fallback == 1);
    assert(setting("Autosave")->screen == RV_SCREEN_KIND_CHOICE);
    assert(setting("Anti-Pop")->screen == RV_SCREEN_KIND_SLIDER);
    for (int i = 3; i < 5; i++) /* the title of the screen that the row opens */
        assert(!strcmp(rv_text(self, setting(names[i])->label), names[i]));

    /* The one in Settings is always there, the other one is off at first. */
    assert(!entry->shown_by && home->shown_by && extension->setting_count == 4);
    for (uint32_t i = 0; i < 4; i++)
        for (uint32_t k = 0; k < 4; k++)
            assert(i == k || extension->settings[i].key != extension->settings[k].key);
    const struct rv_setting *shown = extension->settings;
    while (shown->key != home->shown_by)
        shown++;
    assert(shown->type == RV_SETTING_TYPE_BOOL && !shown->fallback);
}

/* The picture of the home row: only the one with the mark is filled. */
static void test_the_picture(void)
{
    static uint8_t picture[BMap_payload + 119 * 119 * 4], copy[sizeof picture];
    fresh("abcdef");
    uint32_t (*handler)(void *, uint32_t, uint32_t, uintptr_t *, const void *) =
        (uint32_t(*)(void *, uint32_t, uint32_t, uintptr_t *, const void *))handler_at(
            RV_SITE_Settings_Property_slot);
    for (int marked = 0; marked <= 1; marked++) {
        uintptr_t out = (uintptr_t)picture;
        RV_FIELD(picture, BMap_format, uint16_t) = BMapFormat_BGRA8888;
        RV_FIELD(picture, BMap_stride, uint16_t) = 119 * 4;
        RV_FIELD(picture, BMap_bounds + 8, int32_t) = 119;
        RV_FIELD(picture, BMap_bounds + 12, int32_t) = 119;
        for (int i = 0; i < 4; i++)
            picture[BMap_payload + 4 * i + 3] = (uint8_t)(i + (marked ? 5 : 1));
        memcpy(copy, picture, sizeof copy);
        icons_asked = 0;
        assert(handler(power, Property_Bitmap, 9, &out, property) == 0x4321);
        assert(!icons_asked == !marked && !memcmp(copy, picture, sizeof copy));
        icons_asked = 0;
        assert(handler(power, Property_String, 9, &out, property) == 0x4321);
        assert(!icons_asked);
    }
}

/* The line under it: only that one has a smaller font, until it is drawn. */
static void test_the_line_under_the_picture(void)
{
    static uint8_t view[MarqueeTextView_lines];
    fresh("abcdef");
    uint32_t (*handler)(void *, const char *, void *, const void *) =
        (uint32_t(*)(void *, const char *, void *, const void *))handler_at(
            RV_SITE_MarqueeTextView_Draw_slot);
    RV_FIELD(view, View_id, uint32_t) = RES_MediaMenuPreview_Caption_Text;
    RV_FIELD(view, TextView_context + GraphicsContext_font, uint32_t) = 7;
    fonts_set = 0;
    assert(handler(view, "Restart iPod", power, property) == 0x4321 && !fonts_set);
    assert(handler(view, "Restart Immediately", power, property) == 0x4321);
    assert(fonts_set == 2);
}

int main(int count, char **arguments)
{
    assert(count == 2);
    path = arguments[1];
    void *pipe = mmap((void *)DISPLAY_PIPE_BASE, 4096, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(pipe == (void *)DISPLAY_PIPE_BASE);
    test_a_restart_with_the_buttons();
    test_a_restart_without_the_buttons();
    test_the_fade_before_a_restart();
    test_the_screen_before_a_restart();
    test_the_text();
    test_the_screen_is_given_back();
    test_buttons_that_do_not_restart();
    test_the_buttons_do_nothing_else();
    test_the_buttons_alone();
    test_the_buttons_in_a_game();
    test_sleep();
    test_a_sleep_that_does_not_come();
    test_the_last_of_the_battery();
    test_the_time_between_saves();
    test_no_song_wanted();
    test_no_hold_while_asleep();
    test_shuffle();
    test_the_queue_changes();
    test_a_computer();
    test_the_disk_goes_during_a_save();
    test_songs_that_are_gone();
    test_a_song_chosen_first();
    test_a_slow_start();
    test_a_video();
    test_the_settings_change();
    test_damaged_files();
    test_the_power_fails();
    test_a_restart_while_it_comes_back();
    test_nothing_to_work_with();
    test_no_sound();
    test_a_computer_at_the_start();
    test_deep_sleep();
    test_unload();
    test_the_audio_chip();
    test_the_time_of_the_fall();
    test_a_restart_from_the_menu();
    test_a_shutdown();
    test_a_restart_that_does_not_come();
    test_the_menus();
    test_the_picture();
    test_the_line_under_the_picture();
    return 0;
}
