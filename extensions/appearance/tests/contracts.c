/* SPDX-License-Identifier: GPL-3.0-only */

/* The extension's logic against a bitmap bank and a firmware file in host
 * memory: what a theme file must look like to be accepted, that no record
 * writes outside the bitmap it names, what each derived record kind computes,
 * how a switch recovers, how the folder is listed, and which colour each
 * stock draw is mapped to. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A BMap: format, stride, depth half-words, zeros, height and width words, the
 * data length, then the bytes. */
#define HEADER 28
#define MASK_BYTES (HEADER + 4 * 2) /* 4 wide, 2 high, 8-bit mask, stride 4 */
#define PALETTED_BYTES (HEADER + 4 + 2 * 4 + 4 * 2) /* 2 colours, 4 by 2 at 8 bits */
#define RGB_BYTES (HEADER + 2 * 3)   /* 1 by 3 RGB565, stride 2: padded in the bank */
#define ARGB_BYTES (HEADER + 16 * 2) /* 4 by 2 BGRA, stride 16 */
#define WIDE_BYTES (HEADER + 4 + 4 * 4 + 4 * 2)     /* 4 colours, 4 by 2 at 8 bits */
#define CELL_BYTES (HEADER + 24 * 6)                /* 6 by 6 BGRA, stride 24 */
#define HUE_BYTES (HEADER + 8)                      /* 2 by 1 BGRA, stride 8 */
#define TILE_BYTES (HEADER + 4 + 2 * 4 + 156 * 121) /* 2 colours, 78 by 121 at 16 */
#define ALIGNED(n) (((n) + 3) & ~3u)
#define PAD(n) (ALIGNED(n) - (n))

enum {
    AT_MASK = 0,
    AT_PALETTED = AT_MASK + ALIGNED(MASK_BYTES),
    AT_RGB = AT_PALETTED + ALIGNED(PALETTED_BYTES),
    AT_SECOND = AT_RGB + ALIGNED(RGB_BYTES),
    AT_ARGB = AT_SECOND + ALIGNED(PALETTED_BYTES),
    AT_WIDE = AT_ARGB + ALIGNED(ARGB_BYTES),
    AT_CELL = AT_WIDE + ALIGNED(WIDE_BYTES),
    AT_HUE = AT_CELL + ALIGNED(CELL_BYTES),
    AT_MARK = AT_HUE + ALIGNED(HUE_BYTES),
    AT_TILE = AT_MARK + ALIGNED(PALETTED_BYTES),
    BANK_END = AT_TILE + TILE_BYTES,
};

enum {
    MASK = 0,
    PALETTED = 1,
    RGB = 2,
    SECOND = 3,
    ARGB = 4,
    WIDE = 5,
    CELL = 6,
    HUE = 7,
    MARK = 8,
    ICON_TILE = 9
};

static uint8_t host_bank[BANK_END];
static uint8_t stock_bank[sizeof host_bank];

uint8_t Palette_White[4] = {255, 255, 255, 255};

/* The modules' sources in one program. switch.c defines `self` and `main_module`. */
#include "../bmap.c"
#include "../catalog.c"
#include "firmware_crc.h"

/* Pointers of the tile and texture records at their firmware offsets overlap on a
 * 64-bit host. */
#include "osos-2.0.5.h"
#undef GLTile_depth
#undef GLTile_color_stride
#undef GLTile_cover_tile_function
#undef GLTile_cover_spans_function
#undef GLTile_draw_function
#define GLTile_depth 0x8
#define GLTile_color_stride 0x10
#define GLTile_cover_tile_function 0x50
#define GLTile_cover_spans_function 0x58
#define GLTile_draw_function 0x60
#undef GLTexture_width_log2
#undef GLTexture_height_log2
#define GLTexture_width_log2 0x8
#define GLTexture_height_log2 0xc
#include "../cover_background.c"
#include "../cover_corners.c"
#include "../flat_cover.c"
#include "../cover_lines.c"
#include "../font_place.c"
#include "../font_source.c"
#include "../assets.c"
#include "../latch.c"
#include "../look.c"
#include "../page.c"
#include "../font_change.c"
#include "../lz.c"
#include "../render.c"
#include "../selection_bar.c"
#include "../style.c"
#include "../stock_color.c"
#include "../color_mix.c"
#include "../colors.c"
#include "../theme_file.c"
#include "../theme.c"
#include "../theme_picker.c"
#include "../tint.c"
#include "../accent_art.c"
#include "../switch_catalog.c"
#include "../derive.c"
#include "../pack.c"
#include "../stock.c"
#include "../switch.c"

/* The themed module's table beside the switch module's. */
struct themed_descriptor {
    const struct themed_service *themed_table;
};

#pragma push_macro("RV_DESCRIPTOR")
#undef RV_DESCRIPTOR
#define RV_DESCRIPTOR(name_, ...)                                                      \
    static const struct themed_descriptor name_ = {__VA_ARGS__}
#define rv_descriptor themed_descriptor
#define service themed_table
#define module themed_entry_table
#define rv_module_entry themed_entry
#include "../themed_module.c"
#pragma pop_macro("RV_DESCRIPTOR")
#undef rv_descriptor
#undef service
#undef module
#undef rv_module_entry
static uint16_t host_drive[256]; /* the drive's ATA IDENTIFY data */
#define ATA_Identify host_drive
#include "../parts.c"

/* Apple's fonts are not in host memory: a font switch only notes its id. */
static const char *font_drawn = "", *font_wanted = "";
static int font_settled = 1, font_memory = 1, font_refused, font_closed, font_switches;

int fonts_drawn(const char *id)
{
    return !font_refused && !strcmp(id, font_drawn);
}

static int font_by_setting; /* the source follows the Font setting */
static int font_loads, font_choices;

const char *fonts_wanted(void)
{
    extern int32_t rv_setting_int_get(rv_extension_handle, uint16_t);
    if (font_by_setting)
        return rv_setting_int_get(NULL, KEY_FONT) ? "@chosen" : "";
    return font_wanted;
}

#define FONT_SOURCE(id) "@" #id,
const char *const font_bundled[FONT_BUNDLED] = {RVT_FONT_FAMILIES(FONT_SOURCE)};

static int font_module_fails;

int fonts_ready(const char *id)
{
    return !id[0] || !font_module_fails;
}

int fonts_streamed(void)
{
    return font_drawn[0] != 0;
}

int fonts_settled(void)
{
    return font_settled;
}

/* The choice of a font is tested in tests/font_folder.c. */
void font_folder_restart(void)
{
}

void font_own_load(void)
{
    font_loads++;
}

void fonts_chosen(void)
{
    font_choices++;
}

int fonts_reopen(const char *id)
{
    font_switches++;
    if (font_memory) {
        font_drawn = id ? id : "";
        font_refused = 0;
    }
    return font_memory;
}

/* A change in steps: `font_steps` of them, then the switch above. */
static int font_steps = 3, font_step_at;
static const char *font_begun;

void fonts_begin(const char *id)
{
    font_begun = id;
    font_step_at = 0;
}

int fonts_step(void)
{
    assert(font_settled);
    if (++font_step_at < font_steps)
        return FONTS_MORE;
    return fonts_reopen(font_begun) ? FONTS_DONE : FONTS_FAILED;
}

uint32_t fonts_percent(void)
{
    return 100 * (uint32_t)font_step_at / (uint32_t)font_steps;
}

void FontCache_CloseAll(void)
{
    font_closed++;
}

void fonts_use(const char *id)
{
    font_drawn = id;
}

/* The schedule's Apple side: a clock and one time zone. */
static uint8_t clock_now[DateTime_bytes];
static int16_t clock_zone;
static uint8_t clock_dst;

int RTC_ReadDateTime(struct DateTime *out)
{
    memcpy(out, clock_now, sizeof clock_now);
    return 1;
}

int RTC_GetZoneOffsets(int16_t *zone_minutes, uint8_t *dst_minutes)
{
    *zone_minutes = clock_zone;
    *dst_minutes = clock_dst;
    return 1;
}

static uint8_t host_zones[TimeZone_Count * TimeZone_bytes];
#define TimeZones host_zones
static uint8_t host_preferences[PreferencesFile_time_zone_id + 4];
static uint8_t host_browser[MediaBrowser_preferences + sizeof(void *)];
static uint8_t host_app[App_disk_mode_state + 1 > App_browser + sizeof(void *)
                            ? App_disk_mode_state + 1
                            : App_browser + sizeof(void *)] = {[App_disk_mode_state] =
                                                                   DiskModeState_Idle};
void *App = host_app;
#include "../../shared/sun.c"
#include "../../shared/schedule.c"
#include "../dark_mode.c"

/* The artwork provider's Apple side for Menu Covers: a provider in host
 * memory whose audio showcase has albums while `audio_albums` is set, and
 * counters for what taking it apart calls. */
const int32_t MediaArtworkShowcaseAlbumsPerBlock[4] = {2, 2, 2, 3};
const int32_t MediaArtworkShowcaseAlbumLimit[4] = {8, 8, 0, 12};
static uint8_t host_provider[MediaArtworkProvider_pending + 16];
void *MediaArtworkProvider;
static int audio_albums, provider_stops, sessions_deleted, locks_held;

int MediaArtworkShowcase_HasAlbums(const void *showcase)
{
    return showcase == host_provider + MediaArtworkProvider_showcases && audio_albums;
}

void MediaArtworkProvider_Stop(void *provider)
{
    assert(provider == host_provider && !locks_held);
    provider_stops++;
}

void Lock_Acquire(void *lock)
{
    assert(lock == host_provider + MediaArtworkProvider_lock);
    locks_held++;
}

void Lock_Release(void *lock)
{
    assert(lock == host_provider + MediaArtworkProvider_lock && locks_held);
    locks_held--;
}

void ArtworkSession_Delete(void *session)
{
    (void)session;
    assert(locks_held);
    sessions_deleted++;
}

void MediaArtworkShowcase_ResizeAlbums(void *albums, uint32_t count, const void *fill)
{
    (void)fill;
    assert(albums == host_provider + MediaArtworkProvider_showcases +
                         MediaArtworkShowcase_albums);
    assert(count == 0 && locks_held);
    audio_albums = 0;
}

void *MediaArtworkShowcaseWindow_Construct(void *window)
{
    assert(window == host_provider + MediaArtworkProvider_windows);
    memset(window, 0, MediaArtworkShowcaseWindow_hidden + 1);
    return window;
}

void *MediaArtworkAlbumSourceRef_Get(void *reference)
{
    (void)reference;
    return NULL;
}

void *MediaArtworkAlbumSource_GetSlot(void *source, uint32_t slot)
{
    (void)source, (void)slot;
    return NULL;
}

uint32_t U32Vector_Size(const void *vector)
{
    (void)vector;
    return 0;
}

static uint8_t host_player[MediaPlayer_play_state + 1];
void *MediaPlayer_Instance = host_player;

int MediaPlayer_IsPlaying(void *player)
{
    return ((uint8_t *)player)[MediaPlayer_play_state] == 1;
}

/* A backlight timer that last restarted at 0: the clock reads `idle_ms` later. */
static uint8_t host_power[PowerController_backlight_timer + EventTimer_deadline_us + 4];
void *PowerController_Instance = host_power;
static uint32_t idle_ms;

static int slice_clock; /* each look at the clock is a slice later */

uint32_t Clock_GetMicroseconds(void)
{
    static uint32_t slices;
    if (slice_clock)
        return slices += SLICE_US + 1;
    return idle_ms * 1000;
}

/* The screen lock service: the digit with focus. */
static uint8_t host_screen_lock[4];
static int focused_digit;

void *ScreenLockService_Get(void)
{
    return host_screen_lock;
}

int ScreenLockService_GetFocusedDigit(void *service)
{
    assert(service == host_screen_lock);
    return focused_digit;
}

static uint8_t picker[View_bytes], selection_view[View_bytes];
/* The root view of a test that sets it, and whether it holds Cover Flow. */
static uint8_t *flow_view;
static int flow_open;

void *View_FindViewById(void *view, uint32_t id)
{
    if (view == flow_view) {
        assert(id == RES_CoverFlow_GLESView);
        return flow_open ? view : NULL;
    }
    assert(view == picker && id == RES_DateTimePicker_Focus);
    return selection_view;
}

/* The navigator's top controller, on the main menu while `on_main` is set. */
static uint8_t host_navigator[Navigator_top_controller + 8];
static uint8_t host_controller[MainMediaMenuScreenController_screen_definition +
                               ScreenDefinition_screen + 4];
static int on_main = 1;

void *Navigator_Get(void)
{
    RV_FIELD(host_navigator, Navigator_top_controller, uint8_t *) = host_controller;
    RV_FIELD(host_controller + MainMediaMenuScreenController_screen_definition,
             ScreenDefinition_screen, uint32_t) =
        on_main ? RES_MainMenus_Main_Screen : RES_Settings_Legal_Screen;
    return host_navigator;
}

/* Menu Layout's Apple side: the window of a sliding list, and how far the
 * panes have moved. */
static uint8_t list_window[Window_clip + 16];
static int pane_moves, pane_offset;

void *View_GetWindow(void *view)
{
    return view ? list_window : NULL;
}

void View_OffsetBounds(void *view, int dx, int dy, int constraints)
{
    assert(view && !dy && constraints);
    pane_moves++;
    pane_offset += dx;
}

/* The lists' Apple side: a bar drawn in shades of grey over black. */
enum { BAR_WIDTH_MAX = 320, BAR_HEIGHT_MAX = 56, BAR_MARGIN = 2 };

static int bar_picture[BAR_HEIGHT_MAX];
static int bar_drawn[BAR_HEIGHT_MAX + 2 * BAR_MARGIN][BAR_WIDTH_MAX + 2 * BAR_MARGIN];
static int layouts_requested;
void *const ListView_vtable[1], *const ListChildView_vtable[1];
void *const SelectedRowTextView_vtable[1], *const MenuRowBitmapView_vtable[1];

void *UI_GetRootView(void)
{
    return flow_view;
}

void View_RequestLayout(void *view)
{
    assert(view);
    layouts_requested++;
}

void View_InvalidateRect(void *view, const int32_t *rect)
{
    (void)view, (void)rect;
}

void GraphicsContext_CopyRect(void *to, void *from, const int32_t *source,
                              const int32_t *target, uint32_t alpha,
                              const int32_t *mask)
{
    assert(to && from && !mask && alpha && alpha <= 255);
    assert(source[2] - source[0] == target[2] - target[0] &&
           source[3] - source[1] == target[3] - target[1]);
    for (int y = 0; y < target[2] - target[0]; y++)
        for (int x = target[1]; x < target[3]; x++) {
            int *pixel = &bar_drawn[target[0] + y][x];
            *pixel += (bar_picture[source[0] + y] - *pixel) * (int)alpha / 255;
        }
}

#include "../picture_row.c"
#include "../list_rows.c"

/* Tested in tests/playback_bar.c. */
void playback_bar_shape(int radius)
{
    (void)radius;
}

/* The drawing is tested in tests/glass.c. */
uint32_t glass_selection_color(const struct glass_selection *s, int x, int y)
{
    (void)s;
    (void)x;
    (void)y;
    return 0;
}

#include "../menu_layout.c"
/* dark_mode.c has a `choice` too. */
#define choice covers_choice
#include "../menu_covers.c"
#undef choice
#include "../choices.c"

/* The file under test: an rv_file is a cursor into a byte buffer. */
struct rv_file {
    const uint8_t *data;
    uint32_t size, at;
};

/* The firmware file: the bank as built, at CATALOG_FILE_OFFSET, copied when
 * it is opened. */
static uint8_t firmware_image[CATALOG_FILE_OFFSET + BANK_END];
static struct rv_file firmware_file;
static int firmware_open_now, firmware_missing, opens, closes;
static int corrupt_asset = -1; /* this asset's last byte reads back wrong */

static int shape_radius, shape_margin, shape_held;

static const rv_color *canvas_colors;

int rv_ui_look_set(rv_extension_handle s, const struct rv_look *look)
{
    (void)s;
    static const struct rv_look none = {.size = sizeof none};
    /* A look without colours and corners keeps another theme out. */
    assert(!look || look->colors || look->radius);
    if (!look)
        look = &none;
    assert(look->size == sizeof *look && !look->reserved);
    if (shape_held && look->radius)
        return RV_ALREADY_BOUND;
    canvas_colors = look->colors;
    shape_radius = look->radius;
    shape_margin = look->margin;
    return RV_OK;
}

static int open_firmware_file(rv_extension_handle s, struct rv_file **file)
{
    (void)s;
    if (firmware_missing)
        return RV_NOT_FOUND;
    assert(!firmware_open_now);
    memcpy(firmware_image + CATALOG_FILE_OFFSET, stock_bank, sizeof stock_bank);
    if (corrupt_asset >= 0)
        firmware_image[CATALOG_FILE_OFFSET + offset_of((uint32_t)corrupt_asset) +
                       catalog_size((uint32_t)corrupt_asset) - 1] ^= 1;
    firmware_file = (struct rv_file){firmware_image, sizeof firmware_image, 0};
    firmware_open_now = 1;
    opens++;
    *file = &firmware_file;
    return RV_OK;
}

/* The selection bar's RAM words and cached bitmap, and the Now Playing
 * service lookup, which finds nothing here. */
uint8_t SelectionBar_RamGradientStart[4], SelectionBar_RamGradientEnd[4],
    SelectionGradient_Bitmap[0xa8];

void *UI_FindServiceById(uint32_t service_id)
{
    (void)service_id;
    return NULL;
}

void Model_Notify(void *model, uint32_t type, uint32_t property)
{
    (void)model;
    (void)type;
    (void)property;
    assert(0);
}

/* The album art view and the GLES buffer behind the flat cover. */
static uint8_t cover_image[0x100];
static uint16_t render_target[320 * 240];
static int cover_view;

void *GLAlbumArtView_GetImage(void *view)
{
    assert(view == &cover_view);
    return cover_image;
}

void GameGraphics_GetCurrentPixelBuffer(void **out_pixels)
{
    *out_pixels = render_target;
}

int rv_file_read(rv_extension_handle s, struct rv_file *f, void *out, uint32_t bytes,
                 uint32_t *got)
{
    (void)s;
    uint32_t n = f->at >= f->size          ? 0
                 : f->at + bytes > f->size ? f->size - f->at
                                           : bytes;
    memcpy(out, f->data + f->at, n);
    f->at += n;
    *got = n;
    return RV_OK;
}

/* Work runs at once, or with work_waits set, waits for work_deliver. */
static int work_waits;

static struct {
    int (*work)(void *arg);
    void (*done)(void *arg, int result);
    void *arg;
} work_waiting;

int rv_file_async(rv_extension_handle s, enum rv_file_when when, int (*work)(void *arg),
                  void (*done)(void *arg, int result), void *arg)
{
    (void)s;
    assert(when == RV_FILE_WHEN_NOW && !work_waiting.work);
    if (!work_waits) {
        done(arg, work(arg));
        return RV_OK;
    }
    work_waiting.work = work;
    work_waiting.done = done;
    work_waiting.arg = arg;
    return RV_OK;
}

void rv_file_async_cancel(rv_extension_handle s, const void *arg)
{
    (void)s;
    if (work_waiting.arg == arg)
        memset(&work_waiting, 0, sizeof work_waiting);
}

/* The waiting work and its callback, or the callback alone with an error. */
static void work_deliver(int result)
{
    int (*work)(void *arg) = work_waiting.work;
    assert(work);
    work_waiting.work = NULL;
    if (result == RV_OK)
        result = work(work_waiting.arg);
    work_waiting.done(work_waiting.arg, result);
}

/* The same for a look: one from the Themes folder wakes the disk first. */
static void look_delivers(int result)
{
    if (waiting && !waiting->file)
        work_deliver(RV_OK);
    work_deliver(result);
}

int rv_file_seek(rv_extension_handle s, struct rv_file *f, uint32_t offset)
{
    (void)s;
    f->at = offset;
    return RV_OK;
}

int rv_file_size(rv_extension_handle s, struct rv_file *f, uint32_t *size)
{
    (void)s;
    *size = f->size;
    return RV_OK;
}

/* A theme's font has the name a font cut from a variable one keeps. */
int font_family_read(struct rv_file *file, uint32_t offset, uint8_t *buffer, char *out)
{
    (void)file, (void)offset, (void)buffer;
    strcpy(out, "Figtree Light");
    return 1;
}

const rv_text_id font_labels[FONT_CHOICES];

uint32_t rv_copy_utf8(char *out, uint32_t capacity, const char *text)
{
    return (uint32_t)snprintf(out, capacity, "%s", text);
}

static int allocations, alloc_fails; /* blocks out; the next alloc returns NULL */

void *rv_alloc(rv_extension_handle s, uint32_t bytes)
{
    (void)s;
    if (alloc_fails) {
        alloc_fails = 0;
        return NULL;
    }
    allocations++;
    return calloc(1, bytes);
}

void rv_free(rv_extension_handle s, void *block)
{
    (void)s;
    allocations--;
    free(block);
}

static void (*during_next)(void); /* what the firmware does then */

/* Firmware Fixes is not there. */
const void *rv_extension_service(const char *id)
{
    (void)id;
    return NULL;
}

/* rv_hook_next records what a handler passed on and returns `next_result`. */
static uint32_t passed[7], next_result = 0x600d;

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    (void)next;
    passed[0] = a, passed[1] = b, passed[2] = c, passed[3] = d, passed[4] = e,
    passed[5] = f;
    if (during_next)
        during_next();
    return next_result;
}

static int binds,
    bind_failures_at; /* hooks bound now; the bind that fails (1-based), 0 for none */

static int legacy_sites_only;

static uint32_t display_bg_written = 0xffffffffu;

int DisplayPipe_SetBackgroundColor(void *display, uint32_t color)
{
    (void)display;
    display_bg_written = color;
    return 0;
}

int rv_hook_bind(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s;
    if (legacy_sites_only &&
        (hook->site == RV_SITE_ArtworkReflection_Background_word ||
         hook->site == RV_SITE_DisplayPipe_SetBackgroundColor_slot))
        return RV_BAD_SITE;
    if (bind_failures_at && binds + 1 == bind_failures_at)
        return RV_NO_MEMORY;
    binds++;
    return RV_OK;
}

int rv_hook_unbind(rv_extension_handle s, const struct rv_hook *hook)
{
    (void)s;
    (void)hook;
    assert(binds > 0);
    binds--;
    return RV_OK;
}

/* A record to build into a pack: `payload` bytes of `kind`. */
struct rec {
    uint32_t asset, kind, size;
    const uint8_t *payload;
};

/* The Themes folder: names the listing returns, and files opened by id. */
static const char *const *folder;
static unsigned folder_count;
static const char *unreadable; /* an id whose file does not open */

struct built {
    uint8_t bytes[32768];
    uint32_t size;
};
static struct built opened_theme, classic_asset;
/* The font asset rv_file_open returns; no size for a missing asset. */
static uint8_t font_bytes[64];
static uint32_t font_size;
static const char *font_name;
static struct rv_file opened_file, classic_file;
static int open_files;
static const struct built *provided; /* the file open_content returns for PROVIDED_ID */
#define PROVIDED_ID "test"
static void build_theme(struct built *b, const char *id, const char *name);
static void build_classic(struct built *b);
static void build_file_at(struct built *b, const char *id, const char *name,
                          const struct rec *light, uint32_t nlight,
                          const struct rec *dark, uint32_t ndark, const uint8_t *tint,
                          const uint8_t *prefix);

static int open_content(rv_extension_handle s, const char *name, struct rv_file **file)
{
    (void)s;
    char id[RVT_ID_BYTES] = {0};
    assert(!strncmp(name, "Themes/", 7));
    size_t n = strlen(name + 7);
    assert(n > 4 && n - 4 < sizeof id && !strcmp(name + 7 + n - 4, ".rvt"));
    memcpy(id, name + 7, n - 4);
    if (unreadable && !strcmp(id, unreadable))
        return RV_NOT_FOUND;
    assert(!open_files);
    if (provided && !strcmp(id, PROVIDED_ID)) {
        opened_file = (struct rv_file){provided->bytes, provided->size, 0};
    } else {
        build_theme(&opened_theme, id, "Named");
        opened_file = (struct rv_file){opened_theme.bytes, opened_theme.size, 0};
    }
    *file = &opened_file;
    open_files++;
    return RV_OK;
}

void rv_file_close(rv_extension_handle s, struct rv_file *file)
{
    (void)s;
    if (file == &firmware_file) {
        assert(firmware_open_now);
        firmware_open_now = 0;
        closes++;
        return;
    }
    assert((file == &opened_file || file == &classic_file) && open_files == 1);
    assert(!work_waiting.work); /* the work goes before the file it reads */
    open_files--;
}

int rv_file_list(rv_extension_handle s, const char *name,
                 int (*each)(const char *entry, int is_folder, void *arg), void *arg)
{
    (void)s;
    assert(!strcmp(name, "content:Themes"));
    assert(each("Sub", 1, arg));
    for (unsigned i = 0; i < folder_count; i++)
        if (!each(folder[i], 0, arg)) {
            assert(each == note_file); /* a list of the themes reads to the end */
            break;
        }
    return RV_OK;
}

/* The settings store: ints by key, the theme id string, and the blobs. */
static int32_t setting_ints[KEY_GLASS + 1];
/* The change callback ignores writes made while look_busy. */
static int writes_are_the_switchs;

static struct {
    uint16_t key;
    uint32_t bytes;
    uint8_t data[255];
} blobs[16];

static unsigned blob_count;
static char theme_id_setting[RVT_ID_BYTES];

int32_t rv_setting_int_get(rv_extension_handle s, uint16_t key)
{
    (void)s;
    return setting_ints[key];
}

int rv_setting_int_set(rv_extension_handle s, uint16_t key, int32_t value)
{
    (void)s;
    assert(!writes_are_the_switchs || look_busy());
    setting_ints[key] = value;
    if (key == KEY_DARK)
        dark_mode_set(value);
    return RV_OK;
}

uint32_t rv_setting_read(rv_extension_handle s, uint16_t key, void *out,
                         uint32_t capacity)
{
    (void)s;
    if (key != KEY_THEME) {
        assert(key == KEY_FONT_FILES || key >= KEY_CHOICES);
        for (unsigned i = 0; i < blob_count; i++)
            if (blobs[i].key == key) {
                uint32_t bytes = blobs[i].bytes < capacity ? blobs[i].bytes : capacity;
                memcpy(out, blobs[i].data, bytes);
                return bytes;
            }
        return 0;
    }
    uint32_t n = (uint32_t)strlen(theme_id_setting);
    memcpy(out, theme_id_setting, n < capacity ? n : capacity);
    return n;
}

int rv_setting_write(rv_extension_handle s, uint16_t key, uint8_t type,
                     const void *data, uint32_t bytes)
{
    (void)s;
    if (key != KEY_THEME) {
        unsigned i = 0;
        assert(type == RV_SETTING_TYPE_BLOB && bytes <= 255 &&
               (key == KEY_FONT_FILES || key >= KEY_CHOICES));
        while (i < blob_count && blobs[i].key != key)
            i++;
        assert(i < sizeof blobs / sizeof *blobs);
        if (i == blob_count)
            blob_count++;
        blobs[i].key = key;
        blobs[i].bytes = bytes;
        memcpy(blobs[i].data, data, bytes);
        return RV_OK;
    }
    assert(key == KEY_THEME && type == RV_SETTING_TYPE_STRING &&
           bytes < sizeof theme_id_setting);
    memset(theme_id_setting, 0, sizeof theme_id_setting);
    memcpy(theme_id_setting, data, bytes);
    return RV_OK;
}

/* The switch module loads on request; the classic asset holds Classic's
 * colours in both appearances. */
static int module_loaded, module_load_fails;
static unsigned loaded, load_failures; /* a bit for each module */

/* The drawing is tested in tests/glass.c. */
static int host_glass_follow(int choice, const uint8_t *theme)
{
    (void)choice, (void)theme;
    return 0;
}

static void host_rows_follow(int radius, int pictures, int playback,
                             const uint8_t *glass)
{
    (void)playback;
    rows_shape(radius, pictures, glass);
}

int rv_module_load(rv_extension_handle s, uint32_t module)
{
    (void)s;
    if ((module == SWITCH_MODULE && module_load_fails) || load_failures & 1u << module)
        return RV_NO_MEMORY;
    module_loaded |= module == SWITCH_MODULE;
    loaded |= 1u << module;
    return RV_OK;
}

void rv_module_unload(rv_extension_handle s, uint32_t module)
{
    (void)s;
    assert(module <= LAYOUT_MODULE);
    module_loaded &= module != SWITCH_MODULE;
    loaded &= ~(1u << module);
}

static int open_asset(rv_extension_handle s, const char *name, struct rv_file **file)
{
    (void)s;
    if (!strncmp(name, "font-", 5)) {
        assert(!open_files);
        if (!font_size || strcmp(name, font_name))
            return RV_NOT_FOUND;
        classic_file = (struct rv_file){font_bytes, font_size, 0};
        *file = &classic_file;
        open_files++;
        return RV_OK;
    }
    assert(!strcmp(name, "classic"));
    build_classic(&classic_asset);
    classic_file = (struct rv_file){classic_asset.bytes, classic_asset.size, 0};
    *file = &classic_file;
    open_files++;
    return RV_OK;
}

int rv_file_open(rv_extension_handle s, const char *name, enum rv_file_mode mode,
                 struct rv_file **file)
{
    assert(mode == RV_FILE_READ);
    if (!strcmp(name, "firmware:"))
        return open_firmware_file(s, file);
    if (!strncmp(name, "content:", 8))
        return open_content(s, name + 8, file);
    assert(!strncmp(name, "asset:", 6));
    return open_asset(s, name + 6, file);
}

static int redraws;

static int menu_refreshes;

void rv_ui_refresh(rv_extension_handle s, const char *screen)
{
    (void)s;
    if (screen && !strcmp(screen, "appearance")) {
        menu_refreshes++;
        return;
    }
    assert(!screen || !strcmp(screen, "theme"));
}

void rv_ui_redraw(rv_extension_handle s)
{
    (void)s;
    redraws++;
}
static const struct rv_asset_provider *core_provider;
static int provider_held; /* another extension has it */

int rv_asset_provider_set(rv_extension_handle s, const struct rv_asset_provider *p)
{
    (void)s;
    if (provider_held)
        return RV_ALREADY_BOUND;
    core_provider = p;
    return RV_OK;
}

static void white_behind(uint8_t *rgba)
{
    memset(rgba, 255, 4);
}

struct main_service main_table = {
    .cover_curve = {COVER_CURVE_ID, corners_drops, corners_blend, corners_quad},
    .state = &look_state,
    .style_color = style_stock_color,
    .background = white_behind,
    .cover_view = flat_cover_view,
    .glass_set = glass_set,
    .themed = themed_load,
    .font_bundled = font_bundled,
    .pages_colors = look_colors_set,
    .pages_bar = look_bar_set,
};

/* The font files a change reads, one at a time. */
static int holds_wait, holds, releases;
static void (*hold_waiting)(void);

static int host_hold(const char *id, int font, void (*ready)(void))
{
    (void)id;
    assert(!hold_waiting && font == holds % FONT_COUNT);
    holds++;
    if (!holds_wait)
        return 0;
    hold_waiting = ready;
    return 1;
}

static void hold_next(void)
{
    void (*ready)(void) = hold_waiting;
    assert(ready);
    hold_waiting = NULL;
    ready();
}

static void host_release(void)
{
    hold_waiting = NULL;
    releases++;
}

const void *rv_module_service(rv_extension_handle s, uint32_t module)
{
    static const struct corners_service host_corners = {
        {COVER_CURVE_ID, corners_drops, corners_blend, corners_quad},
        corners_follow,
        cover_lines_smooth};
    static const struct rows_service host_rows = {host_rows_follow, rows_restore};
    static const struct glass_service host_glass = {host_glass_follow, NULL};
    static const struct layout_service host_layout = {full_menus_follow};
    static const struct fonts_service host_fonts = {.hold = host_hold,
                                                    .release = host_release};
    const void *const tables[] = {&main_table,   &service,   &themed_table,
                                  &host_corners, &host_rows, &host_glass,
                                  &host_layout,  &host_fonts};
    (void)s;
    assert(module < RV_COUNT(tables));
    return !module || loaded & 1u << module ? tables[module] : NULL;
}

static int timers, timers_fail;

static struct timer_slot {
    void (*callback)(void *arg);
    uint32_t ms;
    int repeat;
} timer_slots[24];

static struct rv_timer *test_timer_start(rv_extension_handle s, uint32_t ms, int repeat,
                                         void (*callback)(void *arg), void *arg)
{
    (void)s, (void)arg;
    if (timers_fail)
        return NULL;
    timers++;
    for (unsigned i = 0; i < RV_COUNT(timer_slots); i++)
        if (!timer_slots[i].callback) {
            timer_slots[i] = (struct timer_slot){callback, ms, repeat};
            return (struct rv_timer *)&timer_slots[i];
        }
    /* Contracts that call a callback themselves leave its timer. */
    return (struct rv_timer *)&timers;
}

struct rv_timer *rv_timer_start(rv_extension_handle s, uint32_t ms,
                                void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 0, callback, arg);
}

struct rv_timer *rv_timer_repeat(rv_extension_handle s, uint32_t ms,
                                 void (*callback)(void *arg), void *arg)
{
    return test_timer_start(s, ms, 1, callback, arg);
}

/* The timer of `callback` runs out; 0 without one. */
static int timer_fires(void (*callback)(void *arg))
{
    for (unsigned i = RV_COUNT(timer_slots); i--;)
        if (timer_slots[i].callback == callback) {
            if (!timer_slots[i].repeat) {
                timer_slots[i].callback = NULL;
                timers--;
            }
            callback(NULL);
            return 1;
        }
    return 0;
}

static void (*posts[4])(void *arg);

int(rv_ui_post)(rv_extension_handle s, void (*callback)(void *arg), void *arg)
{
    (void)s, (void)arg;
    for (unsigned i = 0; i < RV_COUNT(posts); i++)
        if (!posts[i]) {
            posts[i] = callback;
            return RV_OK;
        }
    return RV_NO_MEMORY;
}

static void posts_run(void)
{
    for (unsigned i = 0; i < RV_COUNT(posts); i++) {
        void (*post)(void *arg) = posts[i];
        posts[i] = NULL;
        if (post)
            post(NULL);
    }
}

static int page_shown, page_pushes, page_fails;
static const char *page_up;

int(rv_ui_push)(rv_extension_handle s, const char *screen, void *arg)
{
    (void)s, (void)arg;
    assert((!strcmp(screen, "applying") || !strcmp(screen, "applying-steps")) &&
           !page_shown);
    page_up = screen;
    if (page_fails)
        return RV_NO_MEMORY;
    page_pushes++;
    page_shown = 1;
    return RV_OK;
}

int(rv_ui_close)(rv_extension_handle s, const char *screen)
{
    (void)s;
    assert(!page_shown || !strcmp(screen, page_up));
    page_shown = 0;
    return RV_OK;
}

static void test_timer_stop(rv_extension_handle s, struct rv_timer *timer)
{
    (void)s;
    timers--;
    if ((void *)timer != &timers)
        ((struct timer_slot *)timer)->callback = NULL;
}

void rv_timer_stop(rv_extension_handle s, struct rv_timer **timer)
{
    if (*timer)
        test_timer_stop(s, *timer);
    *timer = NULL;
}

static int reload_offers, reloads;
static int reload_result = RV_OK, offer_result = RV_OK;

int rv_media_library_reload(rv_extension_handle s)
{
    (void)s;
    reloads++;
    return reload_result;
}

int rv_media_library_reload_offer(rv_extension_handle s, const char *title,
                                  const char *detail, void (*later)(void *arg),
                                  void *arg)
{
    (void)s, (void)detail, (void)later, (void)arg;
    assert(!strcmp(title, "Menu Covers"));
    reload_offers++;
    return offer_result;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static void bmap(uint8_t *p, uint32_t format, uint32_t stride, uint32_t depth,
                 uint32_t width, uint32_t height, uint32_t total)
{
    memset(p, 0, total);
    put16(p, format);
    put16(p + 4, stride);
    put16(p + 6, depth);
    put32(p + 16, height);
    put32(p + 20, width);
    put32(p + 24, total - HEADER);
}

/* Palette entries are BGRA. Bitmap 1 is a light square with a darker icon
 * pixel, as a relight expects; bitmap 3 is black and white; bitmap 5 holds
 * the stock accent blue. Bitmap 6 is a selected calendar cell made up for the
 * tests: blue, with white corners and the pixels beside them halfway to white.
 * Bitmap 7 holds a bluish pixel and a grey one. Bitmap 8 is a black checkmark.
 * Bitmap 9 is black in all rows; its second colour is clear. */
static const uint8_t LIGHT[4] = {247, 244, 240, 255}, ICON[4] = {216, 208, 200, 255};
static const uint8_t BLACK[4] = {0, 0, 0, 255}, WHITE[4] = {255, 255, 255, 255};
static const uint8_t BLUE[4] = {197, 108, 35, 255}, GREY[4] = {128, 128, 128, 255};
static const uint8_t HALF_BLUE[4] = {226, 181, 145, 255};

/* Pixel (x, y) of the selected calendar cell. */
static uint8_t *cell_pixel(unsigned x, unsigned y)
{
    return catalog_data(CELL) + HEADER + y * 24 + x * 4;
}

static void build_bank(void)
{
    uint8_t *p = host_bank;
    bmap(p, 8, 4, 8, 4, 2, MASK_BYTES);
    memcpy(p + HEADER, (uint8_t[]){0, 149, 150, 255, 1, 2, 3, 4}, 8);
    p = host_bank + AT_PALETTED;
    bmap(p, 0x64, 4, 8, 4, 2, PALETTED_BYTES);
    put32(p + HEADER, 2);
    memcpy(p + HEADER + 4, LIGHT, 4);
    memcpy(p + HEADER + 8, ICON, 4);
    memcpy(p + HEADER + 12, (uint8_t[]){0, 0, 1, 0, 0, 1, 1, 0}, 8);
    p = host_bank + AT_RGB;
    bmap(p, 0x565, 2, 16, 1, 3, RGB_BYTES);
    p = host_bank + AT_SECOND;
    bmap(p, 0x64, 4, 8, 4, 2, PALETTED_BYTES);
    put32(p + HEADER, 2);
    memcpy(p + HEADER + 4, BLACK, 4);
    memcpy(p + HEADER + 8, WHITE, 4);
    memcpy(p + HEADER + 12, (uint8_t[]){0, 1, 0, 1, 1, 0, 1, 0}, 8);
    p = host_bank + AT_ARGB;
    bmap(p, 0x1888, 16, 32, 4, 2, ARGB_BYTES);
    for (unsigned i = 0; i < 8; i++)
        memcpy(p + HEADER + i * 4, i % 3 ? WHITE : BLUE, 4);
    p[HEADER + 7 * 4 + 3] = 0; /* one clear pixel */
    p = host_bank + AT_WIDE;
    bmap(p, 0x64, 4, 8, 4, 2, WIDE_BYTES);
    put32(p + HEADER, 4);
    memcpy(p + HEADER + 4, BLUE, 4);
    memcpy(p + HEADER + 8, GREY, 4);
    memcpy(p + HEADER + 12, BLACK, 4);
    memcpy(p + HEADER + 16, WHITE, 4);
    memcpy(p + HEADER + 20, (uint8_t[]){0, 1, 2, 3, 3, 2, 1, 0}, 8);
    p = host_bank + AT_CELL;
    bmap(p, 0x1888, 24, 32, 6, 6, CELL_BYTES);
    for (unsigned y = 0; y < 6; y++)
        for (unsigned x = 0; x < 6; x++) {
            unsigned edge_x = x == 0 || x == 5, edge_y = y == 0 || y == 5;
            unsigned beside =
                (edge_x && (y == 1 || y == 4)) || (edge_y && (x == 1 || x == 4));
            memcpy(p + HEADER + y * 24 + x * 4,
                   edge_x && edge_y ? WHITE
                   : beside         ? HALF_BLUE
                                    : BLUE,
                   4);
        }
    p = host_bank + AT_HUE;
    bmap(p, 0x1888, 8, 32, 2, 1, HUE_BYTES);
    memcpy(p + HEADER, BLUE, 4);
    memcpy(p + HEADER + 4, GREY, 4);
    p = host_bank + AT_MARK;
    bmap(p, 0x64, 4, 8, 4, 2, PALETTED_BYTES);
    put32(p + HEADER, 2);
    memcpy(p + HEADER + 4, BLACK, 4);
    memcpy(p + HEADER + 8, (uint8_t[]){0, 0, 0, 128}, 4);
    memcpy(p + HEADER + 12, (uint8_t[]){0, 1, 0, 1, 1, 0, 1, 0}, 8);
    p = host_bank + AT_TILE;
    bmap(p, BMapFormat_Indexed16, 156, 16, 78, 121, TILE_BYTES);
    put32(p + HEADER, 2);
    memcpy(p + HEADER + 4, BLACK, 4);
    memcpy(stock_bank, host_bank, sizeof host_bank);
    for (uint32_t i = 0; i < CATALOG_COUNT; i++)
        catalog_crcs[i] =
            (uint16_t)~crc32_update(0xffffffffu, catalog_data(i), catalog_size(i));
}

static void reset_bank(void)
{
    memcpy(host_bank, stock_bank, sizeof host_bank);
}

static int bank_is_stock(void)
{
    return !memcmp(host_bank, stock_bank, sizeof host_bank);
}

static uint32_t crc(const void *data, uint32_t size)
{
    return ~crc32_update(0xffffffffu, data, size);
}

/* An opaque style prefix with the stock light roles and no tints. */
static void prefix_plain(uint8_t *p)
{
    memset(p, 0, RVT_STYLE_BYTES);
    for (unsigned i = 0; i < RVT_ROLES; i++)
        memcpy(p + RVT_STYLE_COLORS + i * 4, style_stock_color((enum rvt_role)i), 4);
    for (unsigned i = 0; i < RVT_ACCENTS * RVT_ACCENT_SLOTS; i++)
        p[RVT_STYLE_PALETTES + i * 4 + 3] = 255;
}

/* Extension bitmaps appended to every pack written while `asset_table` is set. */
struct asset_payload {
    uint32_t owner, asset, kind, size, decoded;
    const uint8_t *payload;
    uint32_t tint;
};
static const struct asset_payload *asset_table;
static uint32_t asset_table_count;

/* Writes one pack at `pack`; returns the bytes written (header and body). */
static uint32_t write_pack(uint8_t *pack, const struct rec *recs, uint32_t count,
                           const uint8_t *tint, const uint8_t *prefix)
{
    uint8_t *body = pack + RVT_PACK_HEADER_BYTES, *p = body;
    if (prefix)
        memcpy(p, prefix, RVT_STYLE_BYTES);
    else
        prefix_plain(p);
    if (tint)
        memcpy(p + RVT_STYLE_TINTS, tint, RVT_CATALOG_MAX);
    p += RVT_STYLE_BYTES;
    for (uint32_t i = 0; i < count; i++) {
        put32(p, recs[i].asset);
        put32(p + 4, recs[i].kind);
        put32(p + 8, recs[i].size);
        p += 12;
        if (recs[i].size)
            memcpy(p, recs[i].payload, recs[i].size);
        memset(p + recs[i].size, 0, ALIGNED(recs[i].size) - recs[i].size);
        p += ALIGNED(recs[i].size);
    }
    for (uint32_t i = 0; i < asset_table_count; i++) {
        const struct asset_payload *a = asset_table + i;
        put32(p, a->owner);
        put32(p + 4, a->asset);
        put32(p + 8, a->kind);
        put32(p + 12, a->size);
        put32(p + 16, a->decoded);
        put32(p + 20, a->tint);
        p += RVT_EXTENSION_BITMAP_BYTES;
        memcpy(p, a->payload, a->size);
        memset(p + a->size, 0, PAD(a->size));
        p += ALIGNED(a->size);
    }
    uint32_t body_bytes = (uint32_t)(p - body);
    put32(pack + RVT_PACK_RECORDS, count);
    put32(pack + RVT_PACK_EXTENSION_BITMAPS, asset_table_count);
    return RVT_PACK_HEADER_BYTES + body_bytes;
}

/* Where the packs of a built file start: after the largest table. */
#define PACKS_AT RVT_HEADER_MAX_BYTES

/* Recomputes the checksum of the header and its table. */
static void sign_header(struct built *b)
{
    uint32_t sections = le16(b->bytes + RVT_HEADER_SECTIONS);
    put32(b->bytes + RVT_HEADER_CRC, 0);
    put32(b->bytes + RVT_HEADER_CRC,
          crc(b->bytes, RVT_HEADER_BYTES + sections * RVT_SECTION_BYTES));
}

/* The table entry of the section whose name hashes to `name`. */
static uint8_t *section_entry(uint8_t *file, uint32_t name)
{
    uint8_t *entry = file + RVT_HEADER_BYTES;
    for (uint32_t n = le16(file + RVT_HEADER_SECTIONS); n;
         n--, entry += RVT_SECTION_BYTES)
        if (le32(entry + RVT_SECTION_NAME) == name)
            return entry;
    return NULL;
}

/* Recomputes the dark pack's checksum after a test edited the pack. */
static void resign_dark_pack(struct built *b)
{
    uint8_t *entry = section_entry(b->bytes, RVT_HASH_DARK);
    put32(entry + RVT_SECTION_CRC, crc(b->bytes + le32(entry + RVT_SECTION_OFFSET),
                                       le32(entry + RVT_SECTION_STORED)));
    sign_header(b);
}

/* A theme file without sections. */
static void file_begin(struct built *b, const char *id, const char *name)
{
    uint8_t *h = b->bytes;
    memset(b, 0, sizeof *b);
    memcpy(h + RVT_HEADER_MAGIC, "RVT0", 4);
    put16(h + RVT_HEADER_VERSION, RVT_VERSION);
    memcpy(h + RVT_HEADER_FINGERPRINT, fingerprint, RVT_FINGERPRINT_BYTES);
    strcpy((char *)h + RVT_HEADER_ID, id);
    strcpy((char *)h + RVT_HEADER_NAME, name);
    b->size = PACKS_AT;
}

/* The `size` bytes a test wrote at the end of the file become its section
 * `name`. */
static void file_section(struct built *b, uint32_t name, uint32_t size)
{
    uint32_t n = le16(b->bytes + RVT_HEADER_SECTIONS);
    uint8_t *entry = b->bytes + RVT_HEADER_BYTES + n * RVT_SECTION_BYTES;
    assert(n < RVT_SECTIONS_MAX);
    put32(entry + RVT_SECTION_NAME, name);
    entry[RVT_SECTION_KIND] = RVT_SECTION_DATA;
    put32(entry + RVT_SECTION_OFFSET, b->size);
    put32(entry + RVT_SECTION_STORED, size);
    put32(entry + RVT_SECTION_SIZE, size);
    put32(entry + RVT_SECTION_CRC, crc(b->bytes + b->size, size));
    put16(b->bytes + RVT_HEADER_SECTIONS, n + 1);
    b->size += size;
    sign_header(b);
}

/* A theme file: a light pack when `light` is given, then the dark pack. */
static void build_file_at(struct built *b, const char *id, const char *name,
                          const struct rec *light, uint32_t nlight,
                          const struct rec *dark, uint32_t ndark, const uint8_t *tint,
                          const uint8_t *prefix)
{
    file_begin(b, id, name);
    if (light)
        file_section(b, RVT_HASH_LIGHT,
                     write_pack(b->bytes + b->size, light, nlight, NULL, prefix));
    file_section(b, RVT_HASH_DARK,
                 write_pack(b->bytes + b->size, dark, ndark, tint, prefix));
}

/* Classic's style prefixes, light then dark, from the compiled classic asset. */
static uint8_t classic_prefix[2][RVT_STYLE_BYTES];

static void classic_load(void)
{
    static uint8_t file[262144];
    FILE *f = fopen(CLASSIC_RVT, "rb");
    assert(f);
    size_t size = fread(file, 1, sizeof file, f);
    fclose(f);
    assert(size > RVT_HEADER_MAX_BYTES && size < sizeof file);
    for (int dark = 0; dark < 2; dark++) {
        const uint8_t *entry =
            section_entry(file, dark ? RVT_HASH_DARK : RVT_HASH_LIGHT);
        uint32_t at = entry ? le32(entry + RVT_SECTION_OFFSET) : 0;
        assert(at && at + RVT_PACK_HEADER_BYTES + RVT_STYLE_BYTES <= size);
        memcpy(classic_prefix[dark], file + at + RVT_PACK_HEADER_BYTES,
               RVT_STYLE_BYTES);
    }
}

/* The classic asset: Classic's colours in a light and a dark pack, no art. */
static void build_classic(struct built *b)
{
    file_begin(b, "classic", "Classic");
    for (int dark = 0; dark < 2; dark++)
        file_section(
            b, dark ? RVT_HASH_DARK : RVT_HASH_LIGHT,
            write_pack(b->bytes + b->size, NULL, 0, NULL, classic_prefix[dark]));
}

/* Dark Mode as a switch sets it: without a theme, Classic's pack of that
 * appearance comes with it. */
static void set_dark(int dark)
{
    if (!style_from_theme())
        style_set(classic_prefix[!!dark], 0);
    style_set_dark(dark);
}

/* A theme file with the light pack only. */
static void build_light_only(struct built *b, const char *id, const char *name)
{
    file_begin(b, id, name);
    file_section(b, RVT_HASH_LIGHT,
                 write_pack(b->bytes + b->size, NULL, 0, NULL, NULL));
}

static void build_file(struct built *b, const struct rec *light, uint32_t nlight,
                       const struct rec *dark, uint32_t ndark, const uint8_t *tint)
{
    build_file_at(b, "test", "Test", light, nlight, dark, ndark, tint, NULL);
}

static void build(struct built *b, const struct rec *dark, uint32_t ndark,
                  const uint8_t *tint)
{
    build_file(b, NULL, 0, dark, ndark, tint);
}

static void build_theme(struct built *b, const char *id, const char *name)
{
    build_file_at(b, id, name, NULL, 0, NULL, 0, NULL, NULL);
}

static uint32_t record_at(uint32_t i)
{
    return PACKS_AT + RVT_PACK_HEADER_BYTES + RVT_STYLE_BYTES + i;
}

static const uint32_t none[BITMAP_WORDS];
static const struct look TEST_LOOK = {.id = "test", .dark = 1};

/* As main and the switch read a file: the header checked and the dark pack
 * placed by main, opened and applied by the switch. */
static int apply_from(struct built *b, uint32_t *assets, const uint32_t *current)
{
    struct rv_file file = {b->bytes, b->size, 0};
    struct look look = TEST_LOOK;
    struct section place;
    struct pack pack;
    memset(assets, 0, BITMAP_WORDS * 4);
    stock_open();
    int ok = look_pack_place(&file, &look, &place) &&
             pack_open(&file, look.header_crc, &place, &pack) &&
             pack_apply(&pack, assets, current ? current : none);
    stock_close();
    /* As the switch does with the index the pack filled. */
    if (ok)
        assets_commit();
    else
        assets_reserve(0);
    assert(allocations == (live_count ? 1 : 0));
    return ok;
}

/* A switch of `look` to the file `b`, placed as main places it. */
static enum switch_result switch_to(struct built *b, struct look *look)
{
    struct rv_file file = {b->bytes, b->size, 0};
    struct section place;
    if (!look_pack_place(&file, look, &place))
        return SWITCH_LOAD_FAILED;
    return switch_apply(&file, look, &place);
}

static int apply(struct built *b, uint32_t *assets)
{
    return apply_from(b, assets, NULL);
}

static struct rec pixels(uint32_t asset, const uint8_t *payload)
{
    struct layout l;
    assert(catalog_layout(asset, &l));
    return (struct rec){asset, RVT_KIND_PIXELS, catalog_size(asset) - l.start, payload};
}

static uint32_t at_data(uint32_t asset)
{
    struct layout l;
    assert(catalog_layout(asset, &l));
    return l.start;
}

/* Relight vectors from the themes compiler's reference arithmetic
 * (rvt/derive.py), pinned: a bitmap's bytes after the header in the WIDE or
 * PALETTED layout, the rule, and what the iPod must produce. */
static const uint8_t wide_plain_in[] = {4,  0,   0,   0,   230, 236, 240, 255, 70,  80,
                                        90, 255, 150, 160, 170, 255, 255, 255, 255, 255,
                                        0,  1,   2,   1,   0,   2,   3,   0};
static const int32_t wide_plain_rule[RVT_RELIGHT_WORDS] = {
    768, 15360, 25600, 60416, 256, 25600, 25856, 26112, 0, 128, 26112, 26368};
static const uint8_t wide_plain_out[] = {
    4,   0,   0,   0,   100, 100, 100, 255, 101, 101, 101, 255, 102, 102,
    102, 255, 103, 103, 103, 255, 0,   2,   2,   2,   0,   3,   1,   0};
/* A partly covered pixel without a fully covered neighbour is pruned. */
static const uint8_t wide_shadow_in[] = {4, 0,   0,   0,   250, 250, 250, 255, 0,   0,
                                         0, 255, 242, 242, 242, 255, 200, 200, 200, 255,
                                         0, 2,   0,   0,   0,   0,   0,   1};
static const int32_t wide_shadow_rule[RVT_RELIGHT_WORDS] = {
    512, 10240, 40960, 64000, 256, 38400, 38656, 35840, 40, -256, 38912, 39168};
static const uint8_t wide_shadow_out[] = {4,   0,   0, 0, 151, 151, 151, 255, 152, 152,
                                          152, 255, 0, 0, 0,   0,   0,   0,   0,   0,
                                          0,   0,   0, 0, 0,   0,   0,   1};
static const uint8_t paletted_two_in[] = {2,   0,   0, 0, 240, 244, 247, 255, 200, 208,
                                          216, 255, 0, 0, 1,   0,   0,   1,   1,   0};
static const int32_t paletted_two_rule[RVT_RELIGHT_WORDS] = {
    768, 3584, 6400, 55296, 91, 6144, 6144, 101018, -300, -453, 6400, 6400};
static const uint8_t paletted_two_out[] = {2,  0,   0, 0, 24, 24, 24, 255, 25, 25,
                                           25, 255, 0, 0, 1,  0,  0,  1,   1,  0};

static void expect_relight(uint32_t asset, const uint8_t *in, const int32_t *rule,
                           const uint8_t *out)
{
    struct built b;
    uint32_t assets[BITMAP_WORDS],
        at = (uint32_t)(catalog_data(asset) - host_bank) + HEADER;
    uint32_t size = catalog_size(asset) - HEADER;
    uint8_t kept[WIDE_BYTES];
    memcpy(kept, stock_bank + at, size);
    memcpy(stock_bank + at, in, size);
    reset_bank();
    catalog_crcs[asset] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(asset), catalog_size(asset));
    struct rec relight = {asset, RVT_KIND_RELIGHT, RVT_RELIGHT_BYTES,
                          (const uint8_t *)rule};
    build(&b, &relight, 1, NULL);
    assert(apply(&b, assets) && !memcmp(catalog_data(asset) + HEADER, out, size));
    memcpy(stock_bank + at, kept, size);
    reset_bank();
    catalog_crcs[asset] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(asset), catalog_size(asset));
}

/* A theme's glass reaches the main module with its look. A damaged section, or a value
 * the drawing has no room for, fails the switch and keeps the glass on the screen. */
static void glass_sections(const struct built *plain)
{
    static struct built b;

    static const struct {
        uint16_t at;
        uint8_t value;
    } refused[] = {
        {RVT_GLASS_PANES + RVT_GLASS_RADIUS, RVT_GLASS_NOW_PLAYING_RADIUS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_BEND, RVT_GLASS_BEND_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_CLEARNESS, RVT_GLASS_CLEARNESS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_EXTRA, RVT_GLASS_BAR_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_EXTRA, RVT_GLASS_BAR_MIN - 1},
        {RVT_GLASS_PANES + RVT_GLASS_PANE_BYTES + RVT_GLASS_RADIUS,
         RVT_GLASS_COVER_FLOW_RADIUS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_PANE_BYTES + RVT_GLASS_EXTRA,
         RVT_GLASS_WIDTH_MIN / 2 - 1},
        {RVT_GLASS_PANES + RVT_GLASS_PANE_BYTES + RVT_GLASS_EXTRA + 1,
         RVT_GLASS_WIDTH_MAX / 2 + 1},
        {RVT_GLASS_PANES + RVT_GLASS_QUICK_SCROLL * RVT_GLASS_PANE_BYTES +
             RVT_GLASS_RADIUS,
         RVT_GLASS_QUICK_SCROLL_RADIUS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_SEARCH * RVT_GLASS_PANE_BYTES + RVT_GLASS_RADIUS,
         RVT_GLASS_SEARCH_RADIUS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_EXTRA + 5, RVT_GLASS_BAR_RADIUS_MAX + 1},
        {RVT_GLASS_PANES + RVT_GLASS_EXTRA + 5, (RVT_GLASS_CONTROL_RADIUS_MAX + 1)
                                                    << RVT_GLASS_CONTROL_RADIUS_SHIFT},
        {RVT_GLASS_PANES + RVT_GLASS_SEARCH * RVT_GLASS_PANE_BYTES + RVT_GLASS_EXTRA +
             4,
         RVT_GLASS_FIELD_RADIUS_MAX + 1},
    };
    struct look look = TEST_LOOK;
    uint8_t good[RVT_GLASS_BYTES + 40] = {
        1 << RVT_GLASS_NOW_PLAYING | 1 << RVT_GLASS_COVER_FLOW |
        1 << RVT_GLASS_QUICK_SCROLL | 1 << RVT_GLASS_SEARCH};
    good[RVT_GLASS_PANES + RVT_GLASS_EXTRA] = 5;
    uint8_t *flow = good + RVT_GLASS_PANES + RVT_GLASS_PANE_BYTES;
    flow[RVT_GLASS_EXTRA] = RVT_GLASS_WIDTH_MIN / 2;
    flow[RVT_GLASS_EXTRA + 1] = RVT_GLASS_WIDTH_MAX / 2;
    /* The size of today, and of a later format. */
    for (uint32_t size = RVT_GLASS_BYTES; size <= sizeof good; size += 40) {
        b = *plain;
        memcpy(b.bytes + b.size, good, size);
        file_section(&b, RVT_HASH_DARK_GLASS, size);
        glass_of_look[0] = 0;
        assert(switch_to(&b, &look) == SWITCH_OK && glass_of_look[0] &&
               !memcmp(glass_of_look, good, RVT_GLASS_BYTES));
    }
    for (unsigned i = 0; i < RV_COUNT(refused); i++) {
        b = *plain;
        memcpy(b.bytes + b.size, good, RVT_GLASS_BYTES);
        b.bytes[b.size + refused[i].at] = refused[i].value;
        file_section(&b, RVT_HASH_DARK_GLASS, RVT_GLASS_BYTES);
        assert(switch_to(&b, &look) == SWITCH_LOAD_FAILED && glass_of_look[0]);
    }
    b = *plain;
    memcpy(b.bytes + b.size, good, RVT_GLASS_BYTES);
    file_section(&b, RVT_HASH_DARK_GLASS, RVT_GLASS_BYTES);
    b.bytes[b.size - 1] ^= 1;
    assert(switch_to(&b, &look) == SWITCH_LOAD_FAILED && glass_of_look[0]);
    b = *plain;
    file_section(&b, RVT_HASH_DARK_GLASS, RVT_GLASS_BYTES - 1);
    assert(switch_to(&b, &look) == SWITCH_LOAD_FAILED && glass_of_look[0]);
    b = *plain;
    assert(switch_to(&b, &look) == SWITCH_OK && !glass_of_look[0]);
}

static void reader_contracts(void)
{
    uint32_t assets[BITMAP_WORDS];
    struct built b;
    struct look look;
    struct section place;
    struct rv_file file, *opened;
    char provided_id[RVT_ID_BYTES] = PROVIDED_ID;

    /* An empty pack is a valid theme, and the header reader sees its name. */
    build(&b, NULL, 0, NULL);
    provided = &b;
    assert(theme_open(provided_id, 1, &opened, &look, &place) == THEME_OK &&
           !strcmp(look.name, "Test") && look.appearances == RVT_APPEARANCE_DARK &&
           place.offset == PACKS_AT && place.bytes == b.size - PACKS_AT);
    rv_file_close(NULL, opened);
    provided = NULL;
    assert(apply(&b, assets));

    /* A record replaces exactly the bytes after the header, and after the
     * colour count of a paletted bitmap; palette indices are checked. */
    uint8_t mask[4 * 2] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t paletted[2 * 4 + 4 * 2] = {9, 9, 9, 255, 8, 8, 8, 255,
                                       0, 1, 0, 1,   1, 0, 1, 0};
    struct rec two[2] = {pixels(MASK, mask), pixels(PALETTED, paletted)};
    build(&b, two, 2, NULL);
    assert(apply(&b, assets) && bit_test(assets, 0) && bit_test(assets, 1) &&
           !bit_test(assets, 2));
    assert(!memcmp(catalog_data(MASK) + HEADER, mask, sizeof mask));
    assert(!memcmp(catalog_data(PALETTED) + HEADER + 4, paletted, sizeof paletted));
    paletted[8] = 2; /* an index past the two colours */
    build(&b, two, 2, NULL);
    assert(!apply(&b, assets));
    assert(catalog_data(PALETTED)[HEADER + 4 + 8] ==
           0); /* zeroed, never left half written */
    paletted[8] = 0;
    reset_bank();

    /* Records out of order, repeated, naming a size that is not the bitmap's
     * or an unknown kind are refused. */
    struct rec reversed[2] = {pixels(PALETTED, paletted), pixels(MASK, mask)};
    build(&b, reversed, 2, NULL);
    assert(!apply(&b, assets));
    build(&b, two, 2, NULL);
    put32(b.bytes + record_at(8), sizeof mask + 4);
    assert(!apply(&b, assets));
    struct rec unknown = {MASK, RVT_KINDS, sizeof mask, mask};
    build(&b, &unknown, 1, NULL);
    assert(!apply(&b, assets));

    /* The pack's checksum, the header checksum, the fingerprint and the magic
     * each guard the file. */
    build(&b, two, 2, NULL);
    b.bytes[b.size - 1] ^= 1;
    assert(!apply(&b, assets));
    build(&b, two, 2, NULL);
    b.bytes[RVT_HEADER_NAME] = 'U';
    file = (struct rv_file){b.bytes, b.size, 0};
    look = TEST_LOOK;
    assert(!look_pack_place(&file, &look, &place));
    build(&b, two, 2, NULL);
    b.bytes[RVT_HEADER_FINGERPRINT] ^= 1;
    sign_header(&b);
    assert(!apply(&b, assets));
    build(&b, two, 2, NULL);
    b.bytes[RVT_HEADER_MAGIC] = 'X';
    sign_header(&b);
    assert(!apply(&b, assets));
    /* Exactly the format version; another id than the file name's. */
    build(&b, two, 2, NULL);
    put16(b.bytes + RVT_HEADER_VERSION, RVT_VERSION + 1);
    sign_header(&b);
    assert(!apply(&b, assets));
    put16(b.bytes + RVT_HEADER_VERSION, RVT_VERSION - 1);
    sign_header(&b);
    assert(!apply(&b, assets));
    build_file_at(&b, "other", "Test", NULL, 0, two, 2, NULL, NULL);
    assert(!apply(&b, assets));
    reset_bank();

    /* The table holds 1 to RVT_SECTIONS_MAX sections. A pack placed in the
     * table or off a word, stored as lz, of another kind, too small, with
     * another decoded size or with its reserved word set is refused; a section
     * of an unknown name is passed over. */
    build(&b, two, 2, NULL);
    put16(b.bytes + RVT_HEADER_SECTIONS, 0);
    sign_header(&b);
    assert(!apply(&b, assets));
    put16(b.bytes + RVT_HEADER_SECTIONS, RVT_SECTIONS_MAX + 1);
    sign_header(&b);
    assert(!apply(&b, assets));
    for (int wrong = 0; wrong < 7; wrong++) {
        build(&b, two, 2, NULL);
        uint8_t *entry = section_entry(b.bytes, RVT_HASH_DARK);
        if (wrong == 0)
            put32(entry + RVT_SECTION_OFFSET, RVT_HEADER_BYTES);
        else if (wrong == 1)
            put32(entry + RVT_SECTION_OFFSET, PACKS_AT + 2);
        else if (wrong == 2)
            entry[RVT_SECTION_CODEC] = RVT_CODEC_LZ;
        else if (wrong == 3)
            entry[RVT_SECTION_KIND] = RVT_SECTION_DATA + 1;
        else if (wrong == 4) {
            put32(entry + RVT_SECTION_STORED, RVT_PACK_HEADER_BYTES);
            put32(entry + RVT_SECTION_SIZE, RVT_PACK_HEADER_BYTES);
        } else if (wrong == 5)
            put32(entry + RVT_SECTION_SIZE, le32(entry + RVT_SECTION_SIZE) + 4);
        else
            put16(entry + RVT_SECTION_ZERO, 1);
        sign_header(&b);
        file = (struct rv_file){b.bytes, b.size, 0};
        look = TEST_LOOK;
        assert(!look_pack_place(&file, &look, &place));
    }
    file_begin(&b, "test", "Test");
    file_section(&b, 0x12345678, 8);
    file_section(&b, RVT_HASH_DARK, write_pack(b.bytes + b.size, two, 2, NULL, NULL));
    assert(apply(&b, assets) &&
           !memcmp(catalog_data(MASK) + HEADER, mask, sizeof mask));
    glass_sections(&b);
    /* Fonts are found by name; one past RVT_FONT_MAX is none. */
    file_section(&b, RVT_HASH_FONT_REGULAR, 8);
    file_section(&b, RVT_HASH_FONT_BOLD, 12);
    provided = &b;
    assert(theme_open(provided_id, 1, &opened, &look, &place) == THEME_OK &&
           look.fonts == 3);
    rv_file_close(NULL, opened);
    assert(theme_font(provided_id, FONT_BOLD, &opened, &place) && place.bytes == 12 &&
           place.offset == b.size - 12 && place.crc == crc(b.bytes + b.size - 12, 12));
    rv_file_close(NULL, opened);
    put32(section_entry(b.bytes, RVT_HASH_FONT_BOLD) + RVT_SECTION_STORED,
          RVT_FONT_MAX + 1);
    put32(section_entry(b.bytes, RVT_HASH_FONT_BOLD) + RVT_SECTION_SIZE,
          RVT_FONT_MAX + 1);
    sign_header(&b);
    assert(theme_open(provided_id, 1, &opened, &look, &place) == THEME_OK &&
           look.fonts == 1);
    rv_file_close(NULL, opened);
    assert(!theme_font(provided_id, FONT_BOLD, &opened, &place));
    uint8_t header_of[RVT_HEADER_MAX_BYTES];
    const char *family;
    assert(!theme_font_place(provided_id, FONT_BOLD, header_of, &opened, &place,
                             &family) &&
           !family);
    assert(theme_font_place(provided_id, FONT_REGULAR, header_of, &opened, &place,
                            &family));
    rv_file_close(NULL, opened);
    provided = NULL;
    /* The switch sees the file main checked, by its header checksum. */
    build(&b, two, 2, NULL);
    file = (struct rv_file){b.bytes, b.size, 0};
    look = TEST_LOOK;
    assert(look_pack_place(&file, &look, &place));
    {
        struct pack pack;
        assert(!pack_open(&file, look.header_crc ^ 1, &place, &pack));
        assert(pack_open(&file, look.header_crc, &place, &pack) && pack.count == 2);
    }
    reset_bank();

    /* Ids and names: lower-case ASCII ids that are not the built-in's,
     * printable UTF-8 names. */
    static const char *const good_ids[] = {"a", "example", "a-b_c9",
                                           "0123456789012345678901234567890"};
    static const char *const bad_ids[] = {
        "", "Example", "-a", "a b", "classic", "01234567890123456789012345678901"};
    char id[RVT_ID_BYTES];
    for (unsigned i = 0; i < sizeof good_ids / sizeof *good_ids; i++) {
        memset(id, 0, sizeof id);
        strcpy(id, good_ids[i]);
        assert(theme_id_valid(id));
    }
    for (unsigned i = 0; i < sizeof bad_ids / sizeof *bad_ids; i++) {
        memset(id, 0, sizeof id);
        memcpy(id, bad_ids[i],
               strlen(bad_ids[i]) < sizeof id ? strlen(bad_ids[i]) : sizeof id);
        assert(!theme_id_valid(id));
    }
    uint8_t name[RVT_NAME_BYTES] = "Caf\xc3\xa9";
    assert(name_valid(name, sizeof name));
    name[5] = 1; /* a control character after the NUL is not zero padding */
    assert(!name_valid(name, sizeof name));
    name[5] = 0;
    name[0] = 0x7f;
    assert(!name_valid(name, sizeof name));
    name[0] = 0;
    assert(!name_valid(name, sizeof name));
    memset(name, 'a', sizeof name); /* no NUL inside the field */
    assert(!name_valid(name, sizeof name));
    memcpy(name, "\xed\xa0\x80\0", 4); /* a surrogate */
    assert(!name_valid(name, sizeof name));

    /* A style with a tint byte outside the roles or on a bitmap past the
     * catalog, or a clear colour, is refused before anything is written. */
    uint8_t tint[RVT_CATALOG_MAX] = {0};
    tint[MASK] = RVT_TINT_ROLE + RVT_ROLES;
    build(&b, NULL, 0, tint);
    assert(!apply(&b, assets));
    tint[MASK] = 0;
    tint[CATALOG_COUNT] = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    build(&b, NULL, 0, tint);
    assert(!apply(&b, assets));
    tint[CATALOG_COUNT] = 0;
    build(&b, NULL, 0, NULL);
    b.bytes[PACKS_AT + RVT_PACK_HEADER_BYTES + RVT_STYLE_COLORS + 3] = 0;
    assert(!apply(&b, assets));

    /* A tinted mask needs no record. A tinted paletted asset without one is
     * tinted stock art: with darkness coverage its alpha follows its luma. */
    tint[MASK] = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    build(&b, NULL, 0, tint);
    assert(apply(&b, assets) && !bit_test(assets, MASK));
    tint[MASK] = 0;
    tint[SECOND] = (RVT_TINT_ROLE + RVT_ROLE_ICON_TINT) | RVT_TINT_DARKNESS;
    build(&b, NULL, 0, tint);
    assert(apply(&b, assets) && bit_test(assets, SECOND));
    assert(catalog_data(SECOND)[at_data(SECOND) + 3] == 255 &&
           catalog_data(SECOND)[at_data(SECOND) + 7] == 0);
    reset_bank();
    tint[SECOND] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    build(&b, NULL, 0, tint);
    assert(apply(&b, assets) &&
           !memcmp(catalog_data(SECOND) + at_data(SECOND), BLACK, 4));
    tint[SECOND] = RVT_TINT_DARKNESS; /* darkness without a tint */
    build(&b, NULL, 0, tint);
    assert(!apply(&b, assets));
    tint[SECOND] = 0;

    /* Solid coverage rewrites a mask's stock levels: full from the floor up,
     * the rest kept; on a palette it rounds the alpha the same way. Both
     * coverage bits together keep the shading of a record's art, and need one. */
    tint[MASK] = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_SOLID;
    build(&b, NULL, 0, tint);
    assert(apply(&b, assets) && bit_test(assets, MASK));
    assert(!memcmp(catalog_data(MASK) + HEADER,
                   (uint8_t[]){0, 149, 255, 255, 1, 2, 3, 4}, 8));
    reset_bank();
    tint[MASK] = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_SOLID | RVT_TINT_DARKNESS;
    build(&b, NULL, 0, tint);
    assert(!apply(&b, assets));
    tint[MASK] = 0;
    tint[PALETTED] = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_SOLID;
    build(&b, NULL, 0, tint);
    assert(apply(&b, assets) && bit_test(assets, PALETTED));
    assert(catalog_data(PALETTED)[at_data(PALETTED) + 3] == 255 &&
           catalog_data(PALETTED)[at_data(PALETTED) + 7] == 255);
    reset_bank();
    tint[PALETTED] = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_SHADED;
    build(&b, NULL, 0, tint);
    assert(!apply(&b, assets));
    build(&b, two, 2, tint);
    assert(apply(&b, assets) && bit_test(assets, PALETTED));
    reset_bank();
    tint[PALETTED] = 0;

    /* Recolour: a swap is two lookups against the stock colours, not a chain;
     * RGB565 colours must be exact; ARGB pixels are keyed like palette
     * entries, clear ones included; the count must match the payload and stay
     * within RVT_RECOLOR_MAX. */
    uint8_t swap[4 + 16] = {2,   0,   0,   0,   0,   0,   0, 255, 255, 255,
                            255, 255, 255, 255, 255, 255, 0, 0,   0,   255};
    struct rec recolor = {SECOND, RVT_KIND_RECOLOR, sizeof swap, swap};
    build(&b, &recolor, 1, NULL);
    assert(apply(&b, assets) && bit_test(assets, SECOND));
    assert(!memcmp(catalog_data(SECOND) + at_data(SECOND), WHITE, 4) &&
           !memcmp(catalog_data(SECOND) + at_data(SECOND) + 4, BLACK, 4));
    reset_bank();
    uint8_t unsorted[4 + 16];
    memcpy(unsorted, swap, sizeof swap);
    memcpy(unsorted + 4, swap + 12, 8);
    memcpy(unsorted + 12, swap + 4, 8);
    recolor.payload = unsorted;
    build(&b, &recolor, 1, NULL);
    assert(!apply(&b, assets));
    uint8_t rgb_pair[4 + 8] = {1, 0, 0, 0, 0, 0, 0, 255, 0x18, 0x20, 0x29, 255};
    struct rec rgb = {RGB, RVT_KIND_RECOLOR, sizeof rgb_pair, rgb_pair};
    build(&b, &rgb, 1, NULL);
    assert(!apply(&b, assets));
    rgb_pair[8] = 0xf8, rgb_pair[9] = 0, rgb_pair[10] = 0;
    build(&b, &rgb, 1, NULL);
    assert(apply(&b, assets) && catalog_data(RGB)[HEADER] == 0 &&
           catalog_data(RGB)[HEADER + 1] == 0xf8 &&
           catalog_data(RGB)[HEADER + 5] == 0xf8);
    reset_bank();
    struct rec recolor_mask = {MASK, RVT_KIND_RECOLOR, sizeof swap, swap};
    build(&b, &recolor_mask, 1, NULL);
    assert(!apply(&b, assets));
    uint8_t blue_to_red[4 + 8] = {1, 0, 0, 0, 35, 108, 197, 255, 200, 0, 0, 255};
    struct rec recolor_argb = {ARGB, RVT_KIND_RECOLOR, sizeof blue_to_red, blue_to_red};
    build(&b, &recolor_argb, 1, NULL);
    assert(apply(&b, assets));
    assert(!memcmp(catalog_data(ARGB) + HEADER, (uint8_t[]){0, 0, 200, 255}, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 4, WHITE, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 12, (uint8_t[]){0, 0, 200, 255}, 4));
    reset_bank();
    static uint8_t many[4 + (RVT_RECOLOR_MAX + 1) * 8];
    put32(many, RVT_RECOLOR_MAX + 1);
    for (uint32_t i = 0; i <= RVT_RECOLOR_MAX; i++) {
        put32(many + 4 + i * 8, i);
        put32(many + 8 + i * 8, i + 0x1000000u);
    }
    struct rec too_many = {ARGB, RVT_KIND_RECOLOR, sizeof many, many};
    build(&b, &too_many, 1, NULL);
    assert(!apply(&b, assets));
    put32(many, RVT_RECOLOR_MAX);
    struct rec miscounted = {ARGB, RVT_KIND_RECOLOR, sizeof many, many};
    build(&b, &miscounted, 1, NULL);
    assert(!apply(&b, assets)); /* pairs != (size - 4) / 8 */
    uint8_t wrapped[4 + 16];
    memcpy(wrapped, swap, sizeof swap);
    put32(wrapped,
          2 + (1u << 29)); /* a count whose times eight wraps to the payload size */
    struct rec wrapped_count = {SECOND, RVT_KIND_RECOLOR, sizeof wrapped, wrapped};
    build(&b, &wrapped_count, 1, NULL);
    assert(!apply(&b, assets));
    struct rec max_pairs = {ARGB, RVT_KIND_RECOLOR, sizeof many - 8, many};
    build(&b, &max_pairs, 1, NULL);
    assert(apply(&b, assets)); /* a shared map may name colours the bitmap lacks */
    reset_bank();

    /* Invert keeps alpha, also on ARGB and RGB565; a mask cannot be inverted. */
    struct rec invert = {SECOND, RVT_KIND_INVERT, 0, NULL};
    build(&b, &invert, 1, NULL);
    assert(apply(&b, assets) &&
           !memcmp(catalog_data(SECOND) + at_data(SECOND), WHITE, 4));
    reset_bank();
    struct rec invert_argb = {ARGB, RVT_KIND_INVERT, 0, NULL};
    build(&b, &invert_argb, 1, NULL);
    assert(apply(&b, assets));
    assert(!memcmp(catalog_data(ARGB) + HEADER, (uint8_t[]){58, 147, 220, 255}, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 4, (uint8_t[]){0, 0, 0, 255}, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 28, (uint8_t[]){255, 255, 255, 0}, 4));
    reset_bank();
    uint8_t rgb_stock[6];
    memcpy(rgb_stock, stock_bank + AT_RGB + HEADER, 6);
    memcpy(catalog_data(RGB) + HEADER, (uint8_t[]){0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00},
           6);
    memcpy(stock_bank + AT_RGB + HEADER, catalog_data(RGB) + HEADER, 6);
    catalog_crcs[RGB] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(RGB), catalog_size(RGB));
    struct rec invert_rgb = {RGB, RVT_KIND_INVERT, 0, NULL};
    build(&b, &invert_rgb, 1, NULL);
    assert(apply(&b, assets));
    assert(!memcmp(catalog_data(RGB) + HEADER,
                   (uint8_t[]){0xff, 0x07, 0x1f, 0xf8, 0xe0, 0xff}, 6));
    memcpy(stock_bank + AT_RGB + HEADER, rgb_stock, 6);
    reset_bank();
    catalog_crcs[RGB] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(RGB), catalog_size(RGB));
    struct rec invert_mask = {MASK, RVT_KIND_INVERT, 0, NULL};
    build(&b, &invert_mask, 1, NULL);
    assert(!apply(&b, assets));

    /* Relight: the background rows take bg gray, the icon pixel icon gray, and
     * the palette is rebuilt in ascending order; a rule the palette cannot
     * hold, or with words outside their bounds, is refused. */
    int32_t rule[RVT_RELIGHT_WORDS] = {
        3 * 256,  14 * 256, 25 * 256, 216 * 256, 91,       24 * 256,
        24 * 256, 101018,   -300,     -453,      25 * 256, 25 * 256,
    };
    struct rec relight = {PALETTED, RVT_KIND_RELIGHT, sizeof rule,
                          (const uint8_t *)rule};
    build(&b, &relight, 1, NULL);
    assert(apply(&b, assets) && bit_test(assets, PALETTED));
    assert(catalog_data(PALETTED)[at_data(PALETTED)] == 24 &&
           catalog_data(PALETTED)[at_data(PALETTED) + 4] == 25);
    assert(!memcmp(catalog_data(PALETTED) + HEADER + 12,
                   (uint8_t[]){0, 0, 1, 0, 0, 1, 1, 0}, 8));
    reset_bank();
    rule[RVT_RELIGHT_ICON_HI] = 26 * 256;
    build(&b, &relight, 1, NULL);
    assert(!apply(&b, assets));
    rule[RVT_RELIGHT_ICON_HI] = 25 * 256;

    static const struct {
        unsigned word;
        int32_t value;
    } out_of_bounds[] = {
        {RVT_RELIGHT_T_ZERO, -1},           {RVT_RELIGHT_T_FULL, 256 * 256},
        {RVT_RELIGHT_BG_BASE, 1025 * 256},  {RVT_RELIGHT_BG_REF, -256 * 256},
        {RVT_RELIGHT_BG_SLOPE, 17 * 256},   {RVT_RELIGHT_ICON_BASE, -1025 * 256},
        {RVT_RELIGHT_ICON_LUMA, 256 * 256}, {RVT_RELIGHT_ICON_ROW, -256 * 256},
    };

    for (unsigned i = 0; i < sizeof out_of_bounds / sizeof *out_of_bounds; i++) {
        int32_t kept = rule[out_of_bounds[i].word];
        rule[out_of_bounds[i].word] = out_of_bounds[i].value;
        build(&b, &relight, 1, NULL);
        assert(!apply(&b, assets));
        rule[out_of_bounds[i].word] = kept;
    }
    struct rec relight_rgb = {RGB, RVT_KIND_RELIGHT, sizeof rule,
                              (const uint8_t *)rule};
    build(&b, &relight_rgb, 1, NULL);
    assert(!apply(&b, assets));
    expect_relight(WIDE, wide_plain_in, wide_plain_rule, wide_plain_out);
    expect_relight(WIDE, wide_shadow_in, wide_shadow_rule, wide_shadow_out);
    expect_relight(PALETTED, paletted_two_in, paletted_two_rule, paletted_two_out);
    /* Shadow pruning: a partly covered pixel with no fully covered neighbour
     * becomes background. Bitmap 5's third colour is black, far past k; the
     * shade at (1, 0), offset 8 from the row's background, has no full
     * neighbour and is dropped; the same shade at (3, 0) touches the black
     * pixel at (3, 1) and stays a mid gray. */
    uint8_t *wide = catalog_data(WIDE) + at_data(WIDE), wide_stock[24];
    memcpy(wide_stock, wide, 24);
    memcpy(wide, LIGHT, 4);
    memcpy(wide + 4, (uint8_t[]){239, 236, 232, 255}, 4);
    memcpy(wide + 8, BLACK, 4);
    memcpy(wide + 12, LIGHT, 4);
    memcpy(wide + 16, (uint8_t[]){0, 1, 0, 1, 0, 0, 0, 2}, 8);
    memcpy(stock_bank + AT_WIDE + at_data(WIDE), wide, 24);
    catalog_crcs[WIDE] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(WIDE), catalog_size(WIDE));
    int32_t wide_rule[RVT_RELIGHT_WORDS] = {
        3 * 256,  14 * 256, 25 * 256, 216 * 256, 91,       24 * 256,
        24 * 256, 27 * 256, 0,        0,         27 * 256, 27 * 256,
    };
    struct rec relight_wide = {WIDE, RVT_KIND_RELIGHT, sizeof wide_rule,
                               (const uint8_t *)wide_rule};
    build(&b, &relight_wide, 1, NULL);
    assert(apply(&b, assets));
    {
        const uint8_t *rows = catalog_data(WIDE) + at_data(WIDE) + 16;
        const uint8_t *palette = catalog_data(WIDE) + at_data(WIDE);
        assert(palette[rows[1] * 4] == 24); /* pruned to the background gray */
        assert(palette[rows[7] * 4] == 27); /* the black pixel, fully covered */
        assert(palette[rows[3] * 4] == 25); /* kept and blended */
        assert(!memcmp(
            palette,
            (uint8_t[]){24, 24, 24, 255, 25, 25, 25, 255, 27, 27, 27, 255, 0, 0, 0, 0},
            16));
    }
    memcpy(stock_bank + AT_WIDE + at_data(WIDE), wide_stock, 24);
    reset_bank();
    catalog_crcs[WIDE] =
        (uint16_t)~crc32_update(0xffffffffu, catalog_data(WIDE), catalog_size(WIDE));

    /* Alias: applied after the other records, so a source with a higher index
     * is final; a chain, a self alias, a different size and a tinted source
     * are refused; a source of another layout is re-encoded when the palette
     * has room. */
    uint32_t three = SECOND;
    struct rec alias_up[2] = {{PALETTED, RVT_KIND_ALIAS, 4, (const uint8_t *)&three},
                              invert};
    build(&b, alias_up, 2, NULL);
    assert(apply(&b, assets) && !memcmp(catalog_data(PALETTED) + at_data(PALETTED),
                                        catalog_data(SECOND) + at_data(SECOND),
                                        PALETTED_BYTES - HEADER - 4));
    assert(!memcmp(catalog_data(PALETTED) + at_data(PALETTED), WHITE, 4));
    reset_bank();
    uint32_t one = PALETTED;
    struct rec chain[2] = {{PALETTED, RVT_KIND_ALIAS, 4, (const uint8_t *)&three},
                           {SECOND, RVT_KIND_ALIAS, 4, (const uint8_t *)&one}};
    build(&b, chain, 2, NULL);
    assert(!apply(&b, assets));
    struct rec self_alias = {PALETTED, RVT_KIND_ALIAS, 4, (const uint8_t *)&one};
    build(&b, &self_alias, 1, NULL);
    assert(!apply(&b, assets));
    uint32_t two_ = RGB;
    struct rec wrong_size = {PALETTED, RVT_KIND_ALIAS, 4, (const uint8_t *)&two_};
    build(&b, &wrong_size, 1, NULL);
    assert(!apply(&b, assets));
    tint[SECOND] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    build(&b, alias_up, 1, tint);
    assert(!apply(&b, assets));
    tint[SECOND] = 0;
    uint32_t four = ARGB, five = WIDE;
    struct rec argb_into_wide = {WIDE, RVT_KIND_ALIAS, 4, (const uint8_t *)&four};
    build(&b, &argb_into_wide, 1, NULL);
    assert(apply(&b, assets)); /* blue, white and clear white: three of four entries */
    assert(
        !memcmp(catalog_data(WIDE) + at_data(WIDE), BLUE, 4) &&
        !memcmp(catalog_data(WIDE) + at_data(WIDE) + 4, WHITE, 4) &&
        !memcmp(catalog_data(WIDE) + at_data(WIDE) + 8, (uint8_t[]){255, 255, 255, 0},
                4) &&
        !memcmp(catalog_data(WIDE) + at_data(WIDE) + 12, (uint8_t[]){0, 0, 0, 0}, 4) &&
        !memcmp(catalog_data(WIDE) + at_data(WIDE) + 16,
                (uint8_t[]){0, 1, 1, 0, 1, 1, 0, 2}, 8));
    reset_bank();
    struct rec wide_into_argb = {ARGB, RVT_KIND_ALIAS, 4, (const uint8_t *)&five};
    build(&b, &wide_into_argb, 1, NULL);
    assert(apply(&b, assets));
    assert(!memcmp(catalog_data(ARGB) + HEADER, BLUE, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 4, GREY, 4) &&
           !memcmp(catalog_data(ARGB) + HEADER + 28, BLUE, 4));
    reset_bank();
    struct rec wide_into_paletted = {PALETTED, RVT_KIND_ALIAS, 4,
                                     (const uint8_t *)&five};
    build(&b, &wide_into_paletted, 1, NULL);
    assert(!apply(&b, assets)); /* four colours into two entries */
    assert(catalog_data(PALETTED)[at_data(PALETTED)] == 0);
    reset_bank();

    /* A derived record on a bitmap the active look changed fetches stock first;
     * one the look left alone is derived in place. */
    uint32_t current[BITMAP_WORDS] = {0};
    bit_set(current, SECOND);
    memset(catalog_data(SECOND) + at_data(SECOND), 0x55, 8);
    opens = 0;
    build(&b, &invert, 1, NULL);
    assert(apply_from(&b, assets, current) && opens == 1);
    assert(!memcmp(catalog_data(SECOND) + at_data(SECOND), WHITE, 4));
    reset_bank();
    memset(current, 0, sizeof current);

    /* A tint on a derived record is refused. */
    tint[SECOND] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    build(&b, &invert, 1, tint);
    assert(!apply(&b, assets));
    tint[SECOND] = 0;

    /* Compressed pixels decode straight into the bitmap: a literal group,
     * then a match; a long match extends its length; the stream must end
     * where the bitmap is full and must not end before. */
    static const uint8_t lz_paletted[14] = {0x00, 9,   9,    9, 255, 8,    8,
                                            8,    255, 0x04, 0, 1,   0x30, 0x01};
    struct rec lz = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_paletted, lz_paletted};
    build(&b, &lz, 1, NULL);
    assert(apply(&b, assets) && bit_test(assets, PALETTED));
    assert(!memcmp(catalog_data(PALETTED) + at_data(PALETTED),
                   (uint8_t[]){9, 9, 9, 255, 8, 8, 8, 255, 0, 1, 0, 1, 0, 1, 0, 1},
                   16));
    reset_bank();
    static const uint8_t lz_zeros[5] = {0x02, 0, 0xf0, 0x00, 0x0d};
    struct rec lz_argb = {ARGB, RVT_KIND_PIXELS_LZ, sizeof lz_zeros, lz_zeros};
    build(&b, &lz_argb, 1, NULL);
    assert(apply(&b, assets));
    for (unsigned i = 0; i < 32; i++)
        assert(catalog_data(ARGB)[HEADER + i] == 0);
    reset_bank();
    struct rec lz_short = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_paletted - 1,
                           lz_paletted};
    build(&b, &lz_short, 1, NULL);
    assert(!apply(&b, assets) && catalog_data(PALETTED)[at_data(PALETTED)] == 0);
    reset_bank();
    static uint8_t lz_long[15];
    memcpy(lz_long, lz_paletted, 14);
    struct rec lz_trailing = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_long, lz_long};
    build(&b, &lz_trailing, 1, NULL);
    assert(!apply(&b, assets) && catalog_data(PALETTED)[at_data(PALETTED)] == 0);
    reset_bank();
    static const uint8_t lz_backwards[3] = {0x01, 0x00, 0x05};
    struct rec lz_before = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_backwards,
                            lz_backwards};
    build(&b, &lz_before, 1, NULL);
    assert(!apply(&b, assets));
    static const uint8_t lz_overrun[4] = {0x02, 0, 0xf0,
                                          0x00}; /* 18 more bytes than the 16 */
    struct rec lz_over = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_overrun, lz_overrun};
    build(&b, &lz_over, 1, NULL);
    assert(!apply(&b, assets));
    struct rec lz_empty = {PALETTED, RVT_KIND_PIXELS_LZ, 0, lz_paletted};
    build(&b, &lz_empty, 1, NULL);
    assert(!apply(&b, assets));
    reset_bank();
    /* A paletted record's indices are checked after decoding. */
    static const uint8_t lz_bad_index[14] = {0x00, 9,   9,    9, 255, 8,    8,
                                             8,    255, 0x04, 0, 2,   0x30, 0x01};
    struct rec lz_bad = {PALETTED, RVT_KIND_PIXELS_LZ, sizeof lz_bad_index,
                         lz_bad_index};
    build(&b, &lz_bad, 1, NULL);
    assert(!apply(&b, assets) && catalog_data(PALETTED)[at_data(PALETTED)] == 0);
    reset_bank();

    /* A truncated file fails on the record it cuts; what it wrote before
     * stays marked for the switch to restore. */
    build(&b, two, 2, NULL);
    b.size -= 8;
    assert(!apply(&b, assets) && bit_test(assets, MASK) && bit_test(assets, PALETTED));
    assert(!memcmp(catalog_data(MASK) + HEADER, mask, sizeof mask));
    assert(catalog_data(PALETTED)[at_data(PALETTED)] == 0);
    reset_bank();

    /* The CRC-32 vector. */
    assert(crc("123456789", 9) == 0xcbf43926u);
}

/* The switch module over the host firmware file: what a switch leaves in the
 * bank, in the state and in the style, and how it comes back from damage. */
static void switch_contracts(void)
{
    struct built b, classic;
    struct look theme = {
        .id = "test", .name = "Test", .appearances = RVT_APPEARANCE_DARK, .dark = 1};
    struct look stock = {0};
    uint8_t mask[4 * 2] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t paletted[2 * 4 + 4 * 2] = {9, 9, 9, 255, 8, 8, 8, 255,
                                       0, 1, 0, 1,   1, 0, 1, 0};
    struct rec two[2] = {pixels(MASK, mask), pixels(PALETTED, paletted)};
    memset(&look_state, 0, sizeof look_state);
    style_reset();
    set_dark(0);
    style_set_accent(ACCENT_DEFAULT);
    build_classic(&classic);

    /* A theme goes on and comes off; the firmware file is checked once. */
    build(&b, two, 2, NULL);
    opens = closes = 0;
    assert(switch_to(&b, &theme) == SWITCH_OK);
    assert(opens == 2 && closes == 2 &&
           look_state.stock_checked); /* the check, then the switch */
    assert(!strcmp(look_state.active.id, "test") && look_state.active.dark &&
           style_from_theme() && style_dark());
    assert(bit_test(look_state.assets, MASK) && bit_test(look_state.assets, PALETTED));
    /* Under a theme the stock accent art follows the theme's accent fill. */
    assert(bit_test(look_state.assets, WIDE) && bit_test(look_state.accented, WIDE));
    assert(
        !memcmp(catalog_data(WIDE) + at_data(WIDE), (uint8_t[]){197, 108, 35, 255}, 4));
    assert(!memcmp(catalog_data(MASK) + HEADER, mask, sizeof mask));
    assert(switch_to(&classic, &stock) == SWITCH_OK && opens == 3);
    assert(bank_is_stock() && !look_state.active.id[0] && !style_from_theme() &&
           !style_dark());
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        assert(!look_state.assets[i] && !look_state.accented[i]);

    /* Without the firmware file nothing changes. */
    firmware_missing = 1;
    look_state.stock_checked = 0;
    assert(switch_to(&b, &theme) == SWITCH_LOAD_FAILED && bank_is_stock() &&
           !look_state.stock_checked);
    firmware_missing = 0;
    assert(switch_to(&b, &theme) == SWITCH_OK);

    /* A pack that fails part way: the stock light look comes back and every
     * touched bitmap is restored. */
    paletted[8] = 2;
    memcpy(mask, (uint8_t[]){8, 7, 6, 5, 4, 3, 2, 1}, 8);
    two[0] = pixels(MASK, mask);
    build(&b, two, 2, NULL);
    assert(switch_to(&b, &theme) == SWITCH_RECOVERED);
    assert(bank_is_stock() && !look_state.active.id[0] && !style_from_theme() &&
           !style_dark() && style_accent() == ACCENT_DEFAULT && !firmware_open_now);
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        assert(!look_state.assets[i]);
    paletted[8] = 0;

    /* When the firmware file cannot restore a bitmap, theming is off: the
     * attempt's bitmaps stay marked and the file is checked again next time. */
    build(&b, two, 2, NULL);
    assert(switch_to(&b, &theme) == SWITCH_OK);
    corrupt_asset = MASK;
    assert(switch_to(&classic, &stock) == SWITCH_RESTORE_FAILED);
    assert(bit_test(look_state.assets, MASK) && bit_test(look_state.assets, PALETTED) &&
           !look_state.stock_checked && !look_state.active.id[0] &&
           !style_from_theme());
    assert(catalog_data(MASK)[HEADER] == 0); /* zeroed by the failed fetch */
    corrupt_asset = -1;
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock() &&
           look_state.stock_checked);

    /* Classic dark opens the selected cell's corners. A white corner turns
     * clear. The pixel beside it takes the blue at the share it kept. An
     * accent switch restores the cell and opens it again. Stock restores it. */
    struct look dark_red = {.dark = 1, .accent = ACCENT_FIRST + 5};
    assert(!strcmp(rv_text(NULL, accent_labels[dark_red.accent]), "Red"));
    uint8_t mark[2 * 4 + 4 * 2] = {255, 161, 0, 255, 255, 161, 0, 128,
                                   0,   1,   0, 1,   1,   0,   1, 0};
    struct rec dark_mark[1] = {pixels(MARK, mark)};
    build_file_at(&b, "test", "Test", NULL, 0, dark_mark, 1, NULL, classic_prefix[1]);
    for (unsigned round = 0; round < 2; round++) {
        if (round) {
            memcpy(cell_pixel(2, 2), GREY, 4); /* gone once the stock cell is back */
            assert(switch_accent(ACCENT_DEFAULT) == SWITCH_OK);
        } else
            assert(switch_to(&b, &dark_red) == SWITCH_OK && style_dark());
        assert(bit_test(look_state.accented, CELL));
        assert(cell_pixel(0, 0)[3] == 0 && cell_pixel(5, 5)[3] == 0);
        assert(!memcmp(cell_pixel(1, 0), BLUE, 3) && cell_pixel(1, 0)[3] == 127);
        assert(!memcmp(cell_pixel(0, 4), BLUE, 3) && cell_pixel(0, 4)[3] == 127);
        assert(cell_pixel(5, 0)[3] == 0 && cell_pixel(4, 0)[3] == 127 &&
               cell_pixel(5, 1)[3] == 127);
        assert(!memcmp(cell_pixel(2, 2), BLUE, 4) &&
               !memcmp(cell_pixel(2, 0), BLUE, 4));
        /* The pack's checkmark takes the accent text colour and keeps its
         * coverage. */
        const uint8_t *mark_text = style_color(RVT_ROLE_ACCENT_TEXT);
        const uint8_t *entry = catalog_data(MARK) + HEADER + 4;
        assert(mark_text[0] || mark_text[1] || mark_text[2]);
        for (unsigned i = 0; i < 2; i++)
            assert(entry[i * 4] == mark_text[2] && entry[i * 4 + 1] == mark_text[1] &&
                   entry[i * 4 + 2] == mark_text[0] &&
                   entry[i * 4 + 3] == mark[i * 4 + 3]);
        assert(!bit_test(look_state.accented, MARK) &&
               bit_test(look_state.assets, MARK));
    }
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());
    /* In light the bluish art takes the accent's hue at its own brightness.
     * Grey stays grey. The stock checkmark stays black. Blue restores the art. */
    struct look red = {.accent = ACCENT_FIRST + 5};
    assert(switch_to(&classic, &red) == SWITCH_OK &&
           bit_test(look_state.accented, HUE));
    const uint8_t *hue = catalog_data(HUE) + HEADER;
    assert(hue[2] > hue[0] && hue[2] > hue[1] && hue[3] == 255 &&
           !memcmp(hue + 4, GREY, 4));
    int hue_brightness =
        color_brightness((uint8_t[]){hue[2], hue[1], hue[0], 255}) >> 8;
    int blue_brightness =
        color_brightness((uint8_t[]){BLUE[2], BLUE[1], BLUE[0], 255}) >> 8;
    assert(hue_brightness - blue_brightness <= 3 &&
           blue_brightness - hue_brightness <= 3);
    assert(!memcmp(catalog_data(MARK), stock_bank + AT_MARK, PALETTED_BYTES));
    assert(!memcmp(cell_pixel(0, 0), WHITE, 4));
    assert(switch_accent(ACCENT_FIRST) == SWITCH_OK && bank_is_stock());
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* Classic dark gives the pack's day cell the accent fill's hue at its own
     * brightness. Theme gives it Classic dark's blue. Mono leaves it grey. Each
     * look switch starts from the pack's cell. */
    uint8_t dark_cell[2 * 4] = {48, 48, 48, 255, 60, 60, 60, 255};
    struct rec dark_hue[1] = {pixels(HUE, dark_cell)};
    build_file_at(&b, "test", "Test", NULL, 0, dark_hue, 1, NULL, classic_prefix[1]);
    const uint8_t *cell_art = catalog_data(HUE) + HEADER;
    uint8_t first_red[8];
    for (unsigned round = 0; round < 2; round++) {
        assert(switch_to(&b, &dark_red) == SWITCH_OK);
        if (round)
            assert(!memcmp(cell_art, first_red, 8)); /* the hue lands once */
        memcpy(first_red, cell_art, 8);
        assert(cell_art[2] > 48 && cell_art[1] < 48 && cell_art[0] < 48 &&
               cell_art[3] == 255);
        int cell_brightness =
            color_brightness((uint8_t[]){cell_art[2], cell_art[1], cell_art[0], 255}) >>
            8;
        assert(cell_brightness >= 46 && cell_brightness <= 49);
    }
    struct look dark_theme = {.dark = 1},
                dark_mono = {.dark = 1, .accent = ACCENTS - 1};
    assert(switch_to(&b, &dark_theme) == SWITCH_OK && cell_art[0] > cell_art[2]);
    assert(switch_to(&b, &dark_mono) == SWITCH_OK && !memcmp(cell_art, dark_cell, 8));
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* Classic dark replaces the blue playback art with a white glyph. Theme
     * and Red paint it in the accent text colour and keep its coverage. Mono
     * leaves it white. */
    uint8_t glyph[24] = {255, 255, 255, 128, 255, 255, 255, 255};
    struct rec playback = pixels(WIDE, glyph);
    build_file_at(&b, "test", "Test", NULL, 0, &playback, 1, NULL, classic_prefix[1]);
    const uint8_t *icon = catalog_data(WIDE) + at_data(WIDE);
    struct look *painted[] = {&dark_theme, &dark_red};
    for (unsigned i = 0; i < 2; i++) {
        assert(switch_to(&b, painted[i]) == SWITCH_OK);
        const uint8_t *ink = style_color(RVT_ROLE_ACCENT_TEXT);
        assert(ink[0] != 255 || ink[1] != 255 || ink[2] != 255);
        assert(icon[0] == ink[2] && icon[1] == ink[1] && icon[2] == ink[0] &&
               icon[3] == 128);
        assert(!memcmp(icon, icon + 4, 3) && icon[7] == 255);
    }
    assert(switch_to(&b, &dark_mono) == SWITCH_OK &&
           !memcmp(icon, glyph, sizeof glyph));
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* White highlight art takes on_accent while on_accent is not white: Mono
     * on Classic dark paints it, Classic light's white leaves it, another
     * accent restores it, and a theme's tint keeps it. */
    struct look mono = {.accent = ACCENTS - 1};
    assert(!strcmp(rv_text(NULL, accent_labels[mono.accent]), "Mono"));
    assert(switch_to(&classic, &mono) == SWITCH_OK &&
           !bit_test(look_state.accented, SECOND));
    mono.dark = 1;
    assert(switch_to(&classic, &mono) == SWITCH_OK &&
           bit_test(look_state.accented, SECOND));
    assert(!memcmp(catalog_data(SECOND) + at_data(SECOND),
                   (uint8_t[]){24, 24, 24, 255, 24, 24, 24, 255}, 8));
    /* Every bitmap comes back but the selected cell, whose corners Classic
     * dark keeps open. */
    assert(switch_accent(ACCENT_FIRST) == SWITCH_OK &&
           !bit_test(look_state.accented, SECOND));
    for (uint32_t i = 0; i < CATALOG_COUNT; i++)
        assert(i == CELL ? cell_pixel(0, 0)[3] == 0
                         : !memcmp(catalog_data(i),
                                   stock_bank + (catalog_data(i) - host_bank),
                                   catalog_size(i)));
    uint8_t black_labels[RVT_STYLE_BYTES], tinted[RVT_CATALOG_MAX] = {0};
    prefix_plain(black_labels);
    memset(black_labels + RVT_STYLE_COLORS + RVT_ROLE_ON_ACCENT * 4, 0, 3);
    build_file_at(&b, "test", "Test", NULL, 0, NULL, 0, NULL, black_labels);
    assert(switch_to(&b, &theme) == SWITCH_OK && bit_test(look_state.accented, SECOND));
    tinted[SECOND] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    build_file_at(&b, "test", "Test", NULL, 0, NULL, 0, tinted, black_labels);
    assert(switch_to(&b, &theme) == SWITCH_OK &&
           !bit_test(look_state.accented, SECOND));
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* Theme to theme: the second pack applies, then a bitmap only the first
     * touched cannot be restored; the recovery cannot restore it either, so
     * theming is off with both packs' bitmaps marked. */
    struct built second;
    build(&b, two, 2, NULL);
    assert(switch_to(&b, &theme) == SWITCH_OK);
    build(&second, two + 1, 1, NULL);
    corrupt_asset = MASK;
    assert(switch_to(&second, &theme) == SWITCH_RESTORE_FAILED);
    assert(bit_test(look_state.assets, MASK) && bit_test(look_state.assets, PALETTED) &&
           !look_state.stock_checked && !look_state.active.id[0] &&
           !style_from_theme());
    corrupt_asset = -1;
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock() &&
           look_state.stock_checked);

    /* Classic dark: a pack with colours only; one with a tint or a flag is refused. */
    struct look dark = {.dark = 1};
    build(&b, two, 2, NULL);
    assert(switch_to(&b, &dark) == SWITCH_OK && !style_from_theme() && style_dark());
    assert(!memcmp(catalog_data(MASK) + HEADER, mask, sizeof mask));
    uint8_t tint[RVT_CATALOG_MAX] = {0};
    tint[MASK] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    build(&b, NULL, 0, tint);
    assert(switch_to(&b, &dark) == SWITCH_LOAD_FAILED);
    build(&b, NULL, 0, NULL);
    put32(b.bytes + PACKS_AT + RVT_PACK_HEADER_BYTES + RVT_STYLE_FLAGS,
          RVT_FLAG_MENU_COVERS_OFF);
    resign_dark_pack(&b);
    assert(switch_to(&b, &dark) == SWITCH_LOAD_FAILED);
    assert(!memcmp(catalog_data(MASK) + HEADER, mask,
                   sizeof mask)); /* the dark look stays */
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* An accent on Classic recolours the stock accent art from stock pixels
     * and restores it exactly; Blue and Theme Default leave it alone. */
    struct look pink = {.accent = ACCENT_FIRST + 6};
    assert(!strcmp(rv_text(NULL, accent_labels[pink.accent]), "Pink"));
    assert(switch_to(&classic, &pink) == SWITCH_OK &&
           bit_test(look_state.assets, WIDE) && bit_test(look_state.accented, WIDE));
    const uint8_t *fill = style_color(RVT_ROLE_ACCENT_FILL);
    assert(fill[0] == 196 && fill[1] == 30 && fill[2] == 86);
    assert(
        !memcmp(catalog_data(WIDE) + at_data(WIDE), (uint8_t[]){86, 30, 196, 255}, 4));
    assert(
        !memcmp(catalog_data(WIDE) + at_data(WIDE) + 4, GREY, 4)); /* grey stays grey */
    assert(switch_accent(ACCENT_FIRST + 2) == SWITCH_OK); /* Green, from stock again */
    assert(
        !memcmp(catalog_data(WIDE) + at_data(WIDE), (uint8_t[]){25, 126, 57, 255}, 4));
    assert(switch_accent(ACCENT_FIRST) == SWITCH_OK && bank_is_stock() &&
           !bit_test(look_state.assets, WIDE));
    assert(switch_accent(ACCENT_DEFAULT) == SWITCH_OK && bank_is_stock());
    /* A failed restore during an accent change recovers like a switch. */
    assert(switch_accent(pink.accent) == SWITCH_OK);
    corrupt_asset = WIDE;
    assert(switch_accent(ACCENT_FIRST + 2) == SWITCH_RESTORE_FAILED &&
           !look_state.stock_checked && style_accent() == ACCENT_DEFAULT &&
           bit_test(look_state.assets, WIDE));
    corrupt_asset = -1;
    assert(switch_to(&classic, &stock) == SWITCH_OK && bank_is_stock());

    /* A pack that replaces the accent art keeps its own art under any accent. */
    uint8_t wide_art[4 * 4 + 8] = {1, 1, 1, 255, 2, 2, 2, 255, 3, 3, 3, 255,
                                   4, 4, 4, 255, 0, 1, 2, 3,   0, 1, 2, 3};
    struct rec own = pixels(WIDE, wide_art);
    build(&b, &own, 1, NULL);
    theme.accent = pink.accent;
    assert(switch_to(&b, &theme) == SWITCH_OK && !bit_test(look_state.accented, WIDE));
    assert(!memcmp(catalog_data(WIDE) + at_data(WIDE), wide_art, sizeof wide_art));
    assert(switch_accent(ACCENT_FIRST + 2) == SWITCH_OK &&
           !memcmp(catalog_data(WIDE) + at_data(WIDE), wide_art, sizeof wide_art));
    theme.accent = 0;

    /* Unload puts everything back. */
    switch_restore_all();
    assert(bank_is_stock() && !look_state.active.id[0] && !style_from_theme());
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        assert(!look_state.assets[i]);
    assert(!firmware_open_now && !allocations);
}

/* A theme's bitmaps for extensions: the table after a pack's records goes
 * into the index, checked entry by entry; the provider serves the core from
 * the index and the theme file; the index goes when the look does. */
#define OWNER_A 0x1000u
#define OWNER_B 0x2000u
/* A Settings icon: 78 by 121 Mask8, stride 80. */
#define MENU_STRIDE 80
#define MENU_ROWS (MENU_STRIDE * 121)
#define MENU_BMAP_BYTES (HEADER + MENU_ROWS)
#define LZ_BOUND(n) ((n) + ((n) + 7) / 8)
static uint8_t menu_a[MENU_BMAP_BYTES], menu_b[MENU_BMAP_BYTES];
/* menu_lz: the header and a 0xab as 29 literals (four flag bytes), then one
 * match of 9,679 bytes from one byte back: 15 + 3, extended by 37 bytes of
 * 255 and one of 226. */
static uint8_t menu_lz[4 + HEADER + 1 + 2 + 38];
/* A canvas bitmap: 4 by 2 Indexed8 with two colours, raw and as literals. */
static uint8_t small[PALETTED_BYTES], small_lz[LZ_BOUND(PALETTED_BYTES)];

/* `n` bytes as an lz stream of literals: a flag byte per eight. */
static uint32_t lz_literals(uint8_t *out, const uint8_t *in, uint32_t n)
{
    uint32_t written = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (i % 8 == 0)
            out[written++] = 0;
        out[written++] = in[i];
    }
    return written;
}

static void asset_payloads(void)
{
    bmap(menu_a, BMapFormat_Mask8, MENU_STRIDE, 8, 78, 121, sizeof menu_a);
    bmap(menu_b, BMapFormat_Mask8, MENU_STRIDE, 8, 78, 121, sizeof menu_b);
    for (uint32_t i = HEADER; i < sizeof menu_a; i++) {
        menu_a[i] = (uint8_t)(i * 7);
        menu_b[i] = (uint8_t)(i * 3 + 1);
    }
    uint8_t *lz = menu_lz;
    for (uint32_t group = 0; group < 3; group++) {
        *lz++ = 0;
        memcpy(lz, menu_a + 8 * group, 8);
        lz += 8;
    }
    *lz++ = 0x20; /* four header literals, the 0xab, then the match */
    memcpy(lz, menu_a + 24, 4);
    lz += 4;
    *lz++ = 0xab;
    *lz++ = 0xf0;
    *lz++ = 0x00;
    memset(lz, 255, 37);
    lz[37] = 226;
    assert(lz + 38 == menu_lz + sizeof menu_lz);
    bmap(small, BMapFormat_Indexed8, 4, 8, 4, 2, sizeof small);
    put32(small + HEADER, 2);
    memcpy(small + HEADER + 4, LIGHT, 4);
    memcpy(small + HEADER + 8, ICON, 4);
    for (uint32_t i = 0; i < 8; i++)
        small[HEADER + 12 + i] = (uint8_t)(i & 1);
    assert(lz_literals(small_lz, small, sizeof small) == sizeof small_lz);
}

static void with_assets(const struct asset_payload *table, uint32_t count,
                        struct built *b)
{
    asset_table = table;
    asset_table_count = count;
    build(b, NULL, 0, NULL);
    asset_table = NULL;
    asset_table_count = 0;
}

static void prefix_custom(uint8_t *p, const uint8_t roles[RVT_ROLES][3], uint32_t flags,
                          unsigned palette, const uint8_t accent[RVT_ACCENT_SLOTS][3]);

/* 1 when the probe answers the asset with exactly this stream. */
static int probe(uint32_t owner, uint32_t asset, uint8_t codec, uint32_t stored,
                 uint32_t bytes)
{
    struct rv_asset_stream stream = {0xff, 0, 0};
    return replacement(owner, asset, &stream) && stream.codec == codec &&
           stream.stored == stored && stream.bytes == bytes;
}

/* The core's read of a probed stream: 1 when the provider copied `stored`
 * bytes of the asset into `block`; the block is the caller's. */
static int read_stored(uint32_t owner, uint32_t asset, uint8_t *block, uint32_t stored)
{
    memset(block, 0x5a, stored);
    return replacement_read(owner, asset, block, stored);
}

static void assets_contracts(void)
{
    static uint8_t block[MENU_BMAP_BYTES], zeros[MENU_BMAP_BYTES];
    uint32_t assets[BITMAP_WORDS];
    struct built b;
    asset_payloads();
    const struct asset_payload four[4] = {
        {OWNER_A, 5, RVT_EXTENSION_BITMAP, sizeof menu_a, MENU_BMAP_BYTES, menu_a, 0},
        {OWNER_A, 9, RVT_EXTENSION_BITMAP_LZ, sizeof menu_lz, MENU_BMAP_BYTES, menu_lz,
         0},
        {OWNER_B, 1, RVT_EXTENSION_BITMAP, sizeof small, PALETTED_BYTES, small, 0},
        {OWNER_B, 2, RVT_EXTENSION_BITMAP_LZ, sizeof small_lz, PALETTED_BYTES, small_lz,
         0},
    };

    /* A good table: one entry per asset, in order, each payload's offset in
     * the file, the stored bytes, the decoded bytes and the kind. */
    with_assets(four, 4, &b);
    assert(apply(&b, assets) && live_count == 4 && allocations == 1);
    for (unsigned i = 0; i < 4; i++) {
        assert(live[i].owner == four[i].owner && live[i].asset == four[i].asset);
        assert(live[i].kind == four[i].kind && live[i].bytes == four[i].size);
        assert(live[i].decoded == four[i].decoded);
        assert(!memcmp(b.bytes + live[i].offset, four[i].payload, four[i].size));
    }
    assert(live[0].offset == PACKS_AT + RVT_PACK_HEADER_BYTES + RVT_STYLE_BYTES +
                                 RVT_EXTENSION_BITMAP_BYTES);

    /* Refused, the index that was on staying: out of order or repeated keys;
     * a kind that is not a bitmap; a decoded size that is no more than a
     * header or over the cap; a raw payload of another size than decoded; an
     * empty lz stream or one over the literal bound; padding that is not
     * zero; a count the body does not hold, one that leaves a table unread,
     * and a table past the limit. The bitmap itself is the core's to check
     * once decoded. */
    struct asset_payload bad[4];
    memcpy(bad, four, sizeof bad);
    bad[0] = four[1], bad[1] = four[0];
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets) && live_count == 4);
    memcpy(bad, four, sizeof bad);
    bad[1].asset = 5;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[2].owner = OWNER_A, bad[2].asset = 2;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[0].kind = RVT_EXTENSION_KINDS;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[0].kind = 0;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[2].size = bad[2].decoded = HEADER; /* a header without rows */
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[2].size = sizeof small - 1; /* a raw payload of another size */
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[2].size = sizeof small, bad[2].decoded = PALETTED_BYTES + 4;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[1].decoded = RVT_EXTENSION_BITMAP_MAX_BYTES + 1; /* over the cap */
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[1].decoded = RVT_EXTENSION_BITMAP_MAX_BYTES; /* at it: the core decides */
    with_assets(bad, 4, &b);
    assert(apply(&b, assets) && live_count == 4);
    /* A tint word names a role without coverage bits; the index keeps it. */
    memcpy(bad, four, sizeof bad);
    bad[2].tint = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    with_assets(bad, 4, &b);
    assert(apply(&b, assets) && live[2].tint == RVT_TINT_ROLE + RVT_ROLE_TEXT &&
           !live[3].tint);
    bad[2].tint = RVT_TINT_ROLE + RVT_ROLES;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[2].tint = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_DARKNESS;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[2].tint = (RVT_TINT_ROLE + RVT_ROLE_TEXT) | RVT_TINT_SOLID;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    memcpy(bad, four, sizeof bad);
    bad[1].size = 0;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    static uint8_t overlong[LZ_BOUND(MENU_BMAP_BYTES) + 1];
    bad[1].size = sizeof overlong, bad[1].payload = overlong;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    bad[1].size = sizeof overlong - 1;
    with_assets(bad, 4, &b);
    assert(apply(&b, assets) && live_count == 4); /* parsed; the core decides */
    memcpy(bad, four, sizeof bad);
    static uint8_t small_overlong[sizeof small_lz + 1];
    memcpy(small_overlong, small_lz, sizeof small_lz);
    bad[3].size = sizeof small_overlong, bad[3].payload = small_overlong;
    with_assets(bad, 4, &b);
    assert(!apply(&b, assets));
    with_assets(four, 4, &b);
    b.bytes[b.size - 1] ^= 1;
    assert(!apply(&b, assets)); /* the checksum covers the table */
    with_assets(four, 4, &b);
    b.bytes[live[1].offset + sizeof menu_lz] = 1; /* padding after the lz stream */
    resign_dark_pack(&b);
    assert(!apply(&b, assets));
    with_assets(four, 4, &b);
    put32(b.bytes + PACKS_AT + RVT_PACK_EXTENSION_BITMAPS, 5);
    resign_dark_pack(&b);
    assert(!apply(&b, assets));
    put32(b.bytes + PACKS_AT + RVT_PACK_EXTENSION_BITMAPS, 3);
    resign_dark_pack(&b);
    assert(!apply(&b, assets));
    static struct asset_payload many[RVT_EXTENSION_BITMAPS_MAX + 1];
    for (uint32_t i = 0; i < RVT_EXTENSION_BITMAPS_MAX + 1; i++)
        many[i] = (struct asset_payload){
            OWNER_A, i, RVT_EXTENSION_BITMAP_LZ, sizeof menu_lz, MENU_BMAP_BYTES,
            menu_lz, 0};
    with_assets(many, RVT_EXTENSION_BITMAPS_MAX + 1, &b);
    assert(!apply(&b, assets));
    with_assets(many, RVT_EXTENSION_BITMAPS_MAX, &b);
    assert(apply(&b, assets) && live_count == RVT_EXTENSION_BITMAPS_MAX);
    /* A pack without a table leaves no index. */
    build(&b, NULL, 0, NULL);
    assert(apply(&b, assets) && !live_count && !allocations);

    /* The probe answers how a listed asset is stored, nothing for any other;
     * the read copies exactly the stored bytes and nothing for another size. */
    with_assets(four, 4, &b);
    assert(apply(&b, assets));
    provided = &b;
    memcpy(look_state.active.id, PROVIDED_ID, sizeof PROVIDED_ID);
    assert(probe(OWNER_A, 5, RV_ASSET_RAW, sizeof menu_a, MENU_BMAP_BYTES));
    assert(probe(OWNER_A, 9, RV_ASSET_LZ, sizeof menu_lz, MENU_BMAP_BYTES));
    assert(probe(OWNER_B, 1, RV_ASSET_RAW, sizeof small, PALETTED_BYTES));
    assert(probe(OWNER_B, 2, RV_ASSET_LZ, sizeof small_lz, PALETTED_BYTES));
    struct rv_asset_stream none;
    assert(!replacement(OWNER_A, 7, &none) && !replacement(OWNER_A, 4, &none));
    assert(!replacement(OWNER_B, 3, &none) && !replacement(0, 5, &none));
    assert(read_stored(OWNER_A, 5, block, sizeof menu_a) &&
           !memcmp(block, menu_a, sizeof menu_a));
    assert(read_stored(OWNER_A, 9, block, sizeof menu_lz) &&
           !memcmp(block, menu_lz, sizeof menu_lz));
    assert(read_stored(OWNER_B, 1, block, sizeof small) &&
           !memcmp(block, small, sizeof small));
    assert(read_stored(OWNER_B, 2, block, sizeof small_lz) &&
           !memcmp(block, small_lz, sizeof small_lz));
    assert(!read_stored(OWNER_A, 7, block, MENU_BMAP_BYTES));
    assert(!read_stored(OWNER_A, 5, block, sizeof menu_a - 1));
    assert(!read_stored(OWNER_B, 1, block, sizeof menu_a));
    assert(!open_files && allocations == 1);
    /* A file that no longer holds the bytes: cut inside a raw payload or an
     * lz stream. The read says 0 and holds nothing. */
    b.size = live[0].offset + 100;
    assert(!read_stored(OWNER_A, 5, block, sizeof menu_a));
    b.size = live[1].offset + 10;
    assert(!read_stored(OWNER_A, 9, block, sizeof menu_lz));
    assert(!open_files && allocations == 1);
    with_assets(four, 4, &b);
    assert(apply(&b, assets));
    /* A theme file that is gone. */
    provided = NULL;
    unreadable = PROVIDED_ID;
    assert(probe(OWNER_A, 5, RV_ASSET_RAW, sizeof menu_a, MENU_BMAP_BYTES));
    assert(!read_stored(OWNER_A, 5, block, sizeof menu_a) && !open_files);
    unreadable = NULL;
    provided = &b;
    /* Classic dark serves its bitmaps from the classic asset; Classic light
     * has no file. */
    memset(look_state.active.id, 0, sizeof look_state.active.id);
    look_state.active.dark = 1;
    assert(!read_stored(OWNER_A, 5, block, sizeof menu_a) &&
           !open_files); /* the asset here holds none */
    look_state.active.dark = 0;
    assert(!read_stored(OWNER_A, 5, block, sizeof menu_a) && !open_files);
    memcpy(look_state.active.id, PROVIDED_ID, sizeof PROVIDED_ID);

    /* The extension's own bitmap is left alone, until a flat-icon look: then
     * a Settings icon loses the rows under its art, and nothing else changes. */
    memcpy(block, menu_a, sizeof block);
    assert(!adjust(OWNER_A, 7, block, MENU_BMAP_BYTES) &&
           !memcmp(block, menu_a, sizeof block));
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    prefix_custom(prefix, roles, RVT_FLAG_FLAT_ICONS, 0, NULL);
    style_set(prefix, 1);
    assert(adjust(OWNER_A, 7, block, MENU_BMAP_BYTES));
    assert(!memcmp(block, menu_a, HEADER + 79 * MENU_STRIDE) &&
           !memcmp(block + HEADER + 79 * MENU_STRIDE, zeros, (121 - 79) * MENU_STRIDE));
    memcpy(block, small, sizeof small);
    assert(!adjust(OWNER_B, 1, block, PALETTED_BYTES) &&
           !memcmp(block, small, sizeof small));
    memcpy(block, menu_a, sizeof block);
    put16(block, BMapFormat_Indexed8);
    assert(!adjust(OWNER_A, 7, block, MENU_BMAP_BYTES));
    put16(block, BMapFormat_Mask8);
    assert(!adjust(OWNER_A, 7, block, MENU_BMAP_BYTES - 1));
    put32(block + 20, 80);
    assert(!adjust(OWNER_A, 7, block, MENU_BMAP_BYTES));
    assert(!memcmp(block + HEADER, menu_a + HEADER, MENU_ROWS));
    style_reset();

    /* A tinted replacement: the decoded picture's palette entries take the
     * role's colour and keep their alpha; a Settings icon under a tint word
     * is left to the core, which draws it in the icon tint anyway. */
    struct asset_payload tinted[4];
    memcpy(tinted, four, sizeof tinted);
    tinted[2].tint = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    tinted[0].tint = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    with_assets(tinted, 4, &b);
    assert(apply(&b, assets));
    static const uint8_t text_role[RVT_ROLES][3] = {
        [RVT_ROLE_TEXT] = {0x12, 0x34, 0x56}};
    prefix_custom(prefix, text_role, 0, 0, NULL);
    style_set(prefix, 1);
    memcpy(block, small, sizeof small);
    assert(adjust(OWNER_B, 1, block, PALETTED_BYTES));
    static const uint8_t painted_light[4] = {0x56, 0x34, 0x12, 255};
    assert(!memcmp(block + HEADER + 4, painted_light, 4) &&
           block[HEADER + 11] == ICON[3] &&
           !memcmp(block + HEADER + 8, "\x56\x34\x12", 3) &&
           !memcmp(block + HEADER + 12, small + HEADER + 12, 8));
    memcpy(block, small, sizeof small);
    assert(!adjust(OWNER_B, 2, block, PALETTED_BYTES) &&
           !memcmp(block, small, sizeof small));
    memcpy(block, menu_a, sizeof block);
    assert(!adjust(OWNER_A, 5, block, MENU_BMAP_BYTES) &&
           !memcmp(block, menu_a, sizeof block));
    /* BGRA rows: covered pixels are painted, clear ones stay. */
    static uint8_t argb[HEADER + 16 * 2];
    bmap(argb, BMapFormat_BGRA8888, 16, 32, 4, 2, sizeof argb);
    for (uint32_t i = 0; i < 8; i++)
        memcpy(argb + HEADER + i * 4, i & 1 ? "\x01\x02\x03\x80" : "\x09\x09\x09\x00",
               4);
    assert(tint_bmap(argb, sizeof argb, style_color(RVT_ROLE_TEXT)));
    for (uint32_t i = 0; i < 8; i++)
        assert(!memcmp(argb + HEADER + i * 4,
                       i & 1 ? "\x56\x34\x12\x80" : "\x09\x09\x09\x00", 4));
    put16(argb, BMapFormat_RGB565);
    assert(!tint_bmap(argb, sizeof argb, style_color(RVT_ROLE_TEXT)));
    style_reset();
    with_assets(four, 4, &b);
    assert(apply(&b, assets));

    /* The end of disk mode checks the theme file's header: the same file
     * keeps the index, another under the id or none ends it. */
    look_state.active.header_crc = le32(b.bytes + RVT_HEADER_CRC);
    look_volume_changed();
    assert(probe(OWNER_A, 5, RV_ASSET_RAW, sizeof menu_a, MENU_BMAP_BYTES) &&
           live_count == 4);
    struct built swapped;
    asset_table = four, asset_table_count = 4;
    build_file_at(&swapped, PROVIDED_ID, "Other", NULL, 0, NULL, 0, NULL, NULL);
    asset_table = NULL, asset_table_count = 0;
    provided = &swapped;
    look_volume_changed();
    assert(!replacement(OWNER_A, 5, &none));
    assert(!live_count && !allocations && !open_files);
    assert(apply(&b, assets) && live_count == 4);
    unreadable = PROVIDED_ID;
    look_volume_changed();
    assert(!live_count && !allocations && !open_files);
    unreadable = NULL;
    provided = &b;

    /* The switch: a look with bitmaps holds the index; the stock look, a
     * recovered switch and unload free it; a switch that fails before it
     * changes anything keeps the index of the look that stays. */
    struct look theme = {
        .id = "test", .name = "Test", .appearances = RVT_APPEARANCE_DARK, .dark = 1};
    struct look stock = {0};
    struct built classic;
    build_classic(&classic);
    with_assets(four, 4, &b);
    assert(switch_to(&b, &theme) == SWITCH_OK && live_count == 4 && allocations == 1);
    assert(switch_to(&classic, &stock) == SWITCH_OK && !live_count && !allocations);
    assert(switch_to(&b, &theme) == SWITCH_OK && live_count == 4);
    struct built failing;
    memcpy(bad, four, sizeof bad);
    bad[0].kind = RVT_EXTENSION_KINDS; /* no records: a bad table alone */
    with_assets(bad, 4, &failing);
    assert(switch_to(&failing, &theme) == SWITCH_LOAD_FAILED && live_count == 4 &&
           allocations == 1);
    uint8_t paletted[2 * 4 + 4 * 2] = {9, 9, 9, 255, 8, 8, 8, 255,
                                       0, 1, 0, 2,   1, 0, 1, 0};
    struct rec broken = pixels(PALETTED, paletted);
    asset_table = four, asset_table_count = 4;
    build(&failing, &broken, 1, NULL);
    asset_table = NULL, asset_table_count = 0;
    assert(switch_to(&failing, &theme) == SWITCH_RECOVERED && !live_count &&
           !allocations);
    assert(switch_to(&b, &theme) == SWITCH_OK && live_count == 4);
    switch_restore_all();
    assert(!live_count && !allocations && bank_is_stock());
    provided = NULL;
    memset(&look_state.active, 0, sizeof look_state.active);
}

static void scan_contracts(void)
{
    static const char *const names[] = {"zeta.rvt",  "ALPHA.RVT",  "Mid.Rvt",
                                        "notes.txt", "BAD~1.RVT",  "classic.rvt",
                                        "alpha.rvt", "broken.rvt", "-dash.rvt"};
    struct theme_entry entries[64];
    int overflow = 1;
    folder = names;
    folder_count = sizeof names / sizeof *names;
    unreadable = "broken";
    /* Counted: zeta, ALPHA, Mid, alpha, broken; listed in order without the
     * duplicate and the file that does not open. */
    assert(theme_count() == 5);
    uint32_t n = theme_scan(entries, 64, &overflow);
    assert(n == 3 && !overflow);
    assert(!strcmp(entries[0].id, "alpha") && !strcmp(entries[1].id, "mid") &&
           !strcmp(entries[2].id, "zeta"));
    assert(!strcmp(entries[0].name, "Named"));

    /* More files than the list holds: the first in order are kept and the
     * overflow reported; a smaller capacity caps the same way. */
    static char many_names[70][16];
    static const char *many[70];
    for (unsigned i = 0; i < 70; i++) {
        snprintf(many_names[i], sizeof many_names[i], "t%02u.rvt", 69 - i);
        many[i] = many_names[i];
    }
    folder = many;
    folder_count = 70;
    unreadable = NULL;
    assert(theme_count() == 70);
    n = theme_scan(entries, 64, &overflow);
    assert(n == 64 && overflow && !strcmp(entries[0].id, "t00") &&
           !strcmp(entries[63].id, "t63"));
    n = theme_scan(entries, 3, &overflow);
    assert(n == 3 && overflow && !strcmp(entries[2].id, "t02"));

    /* Opening a theme: by id, in the appearance asked for or the one it has;
     * the reserved id and a missing file are unavailable. */
    struct rv_file *file;
    struct look look;
    struct section place;
    char id[RVT_ID_BYTES] = "t05";
    assert(theme_open(id, 1, &file, &look, &place) == THEME_OK && look.dark && file);
    rv_file_close(NULL, file);
    assert(theme_open(id, 0, &file, &look, &place) == THEME_NOT_IN_APPEARANCE &&
           look.dark && file);
    assert(!strcmp(look.id, "t05") && look.appearances == RVT_APPEARANCE_DARK);
    assert(place.offset == PACKS_AT && place.bytes == opened_theme.size - PACKS_AT);
    rv_file_close(NULL, file);
    strcpy(id, "classic");
    assert(theme_open(id, 1, &file, &look, &place) == THEME_UNAVAILABLE && !file);
    strcpy(id, "broken");
    unreadable = "broken";
    assert(theme_open(id, 1, &file, &look, &place) == THEME_UNAVAILABLE && !file);
    assert(!open_files);
}

/* A style prefix with the given role colours (RGB), flags and one accent palette. */
static void prefix_custom(uint8_t *p, const uint8_t roles[RVT_ROLES][3], uint32_t flags,
                          unsigned palette, const uint8_t accent[RVT_ACCENT_SLOTS][3])
{
    prefix_plain(p);
    for (unsigned i = 0; i < RVT_ROLES; i++)
        memcpy(p + RVT_STYLE_COLORS + i * 4, roles[i], 3);
    put32(p + RVT_STYLE_FLAGS, flags);
    if (accent)
        for (unsigned i = 0; i < RVT_ACCENT_SLOTS; i++)
            memcpy(p + RVT_STYLE_PALETTES + (palette * RVT_ACCENT_SLOTS + i) * 4,
                   accent[i], 3);
}

static void expect_text(const uint8_t *color, uint32_t view, uint8_t r, uint8_t g,
                        uint8_t b)
{
    uint8_t mapped[4];
    const uint8_t *out = map_text(color, view, mapped);
    assert(out[0] == r && out[1] == g && out[2] == b && out[3] == color[3]);
}

static void expect_fill(const uint8_t *color, uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t mapped[4];
    const uint8_t *out = map_fill(color, mapped);
    assert(out[0] == r && out[1] == g && out[2] == b && out[3] == color[3]);
}

static void expect_background(uint32_t r, uint32_t g, uint32_t b, uint32_t rgb565)
{
    assert(clear_color(0x10000, 0x10000, 0x10000, 0x4321, NULL) == 0x600d);
    assert(passed[0] == r && passed[1] == g && passed[2] == b && passed[3] == 0x4321);
    assert(bind_reflection(background_themed()));
    assert((reflection_bound ? reflection_word.word : 0xffff) == rgb565);
    assert(bind_reflection(0));
}

static void expect_bar(const uint8_t *color, enum bar_slot slot, unsigned well,
                       uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t mapped[4];
    const uint8_t *out = map_bar_label(color, slot, well, mapped);
    assert(out[0] == r && out[1] == g && out[2] == b && out[3] == color[3]);
}

static void expect_day(const uint8_t *color, uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t mapped[4];
    const uint8_t *out = map_calendar_day(color, mapped);
    assert(out[0] == r && out[1] == g && out[2] == b && out[3] == color[3]);
}

static const uint8_t white[] = {255, 255, 255, 173},
                     light_gray[] = {0xee, 0xee, 0xee, 9},
                     pale_gray[] = {0xb0, 0xb0, 0xb0, 10},
                     below_gray[] = {0xaf, 0xaf, 0xaf, 11},
                     cover_border[] = {0x7e, 0x81, 0x83, 127},
                     accent_fill[] = {0x23, 0x6c, 0xc5, 91},
                     accent_text[] = {0x31, 0x85, 0xd0, 77}, black[] = {0, 0, 0, 123},
                     dim_text[] = {0x80, 0x80, 0x80, 5},
                     light_text[] = {0x81, 0x81, 0x81, 6},
                     inactive_day[] = {0x66, 0x66, 0x66, 255};

enum { ORDINARY_VIEW = 0x0dad0001 };

#define DARK16(c) ((uint32_t)(c) * 0x10000 / 255)

/* Classic with Theme Default or Blue is exact in both appearances. */
static void classic_mapping(void)
{
    for (unsigned a = ACCENT_DEFAULT; a <= ACCENT_FIRST; a++) {
        style_set_accent(a);
        for (int dark = 0; dark < 2; dark++) {
            set_dark(dark);
            for (unsigned c = 0; c < 256; c++) {
                const uint8_t native_gray[] = {(uint8_t)c, (uint8_t)c, (uint8_t)c, 33};
                uint8_t fill_shade =
                    (uint8_t)(dark && c >= 0xb0 ? 0x18 + (255 - c) / 4 : c);
                uint8_t text_shade = (uint8_t)(dark && c <= 0x80 ? 0xe8 - c / 2 : c);
                expect_fill(native_gray, fill_shade, fill_shade, fill_shade);
                expect_text(native_gray, ORDINARY_VIEW, text_shade, text_shade,
                            text_shade);
            }
            expect_text(Palette_White, ORDINARY_VIEW, 255, 255, 255);
            expect_text(white, ORDINARY_VIEW, 255, 255, 255);
            if (dark) {
                expect_fill(cover_border, 0x38, 0x38, 0x38);
                expect_fill(accent_fill, 0, 161, 255);
                expect_text(accent_fill, ORDINARY_VIEW, 0, 161, 255);
                expect_text(accent_text, ORDINARY_VIEW, 0, 161, 255);
                expect_background(DARK16(0x18), DARK16(0x18), DARK16(0x18), 0x18c3);
            } else {
                expect_fill(cover_border, 0x7e, 0x81, 0x83);
                expect_fill(accent_fill, 0x23, 0x6c, 0xc5);
                expect_text(accent_fill, ORDINARY_VIEW, 0x23, 0x6c, 0xc5);
                expect_text(accent_text, ORDINARY_VIEW, 0x31, 0x85, 0xd0);
                expect_background(0x10000, 0x10000, 0x10000, 0xffff);
            }
        }
    }
    set_dark(0);
    style_set_accent(ACCENT_DEFAULT);
}

enum { COPIED_DAY = 0x0dad8001 };

static int copied_panes; /* whether the fake core has the copied pane */

uint32_t rv_ui_stock_view(uint32_t view)
{
    return copied_panes && view == COPIED_DAY ? RES_Alarms_PickDate_Preivew_NumericDay
                                              : view;
}

/* The day number of a copied Calendars pane keeps its stock black in dark
 * mode, as the stock pane's does. */
static void copied_view_text(void)
{
    set_dark(1);
    expect_text(black, RES_Alarms_PickDate_Preivew_NumericDay, 0, 0, 0);
    assert(rv_ui_stock_view(COPIED_DAY) == COPIED_DAY);
    copied_panes = 1;
    assert(rv_ui_stock_view(COPIED_DAY) == RES_Alarms_PickDate_Preivew_NumericDay);
    assert(rv_ui_stock_view(ORDINARY_VIEW) == ORDINARY_VIEW);
    expect_text(black, rv_ui_stock_view(COPIED_DAY), 0, 0, 0);
    copied_panes = 0;
    set_dark(0);
}

static void accent_mapping(void)
{
    /* Purple recolours accents but leaves Classic light surfaces and text alone. */
    style_set_accent(ACCENT_FIRST + 7);
    assert(!strcmp(rv_text(NULL, accent_labels[ACCENT_FIRST + 7]), "Purple"));
    set_dark(0);
    expect_fill(white, 255, 255, 255);
    expect_fill(light_gray, 0xee, 0xee, 0xee);
    expect_fill(cover_border, 0x7e, 0x81, 0x83);
    expect_text(black, ORDINARY_VIEW, 0, 0, 0);
    expect_text(dim_text, ORDINARY_VIEW, 0x80, 0x80, 0x80);
    expect_text(Palette_White, ORDINARY_VIEW, 255, 255, 255);
    expect_fill(accent_fill, 137, 68, 171);
    expect_text(accent_fill, ORDINARY_VIEW, 137, 68, 171);
    expect_text(accent_text, ORDINARY_VIEW, 137, 68, 171);
    expect_background(0x10000, 0x10000, 0x10000, 0xffff);
    set_dark(1);
    expect_fill(white, 0x18, 0x18, 0x18);
    expect_fill(accent_fill, 150, 78, 188);
    expect_text(accent_fill, ORDINARY_VIEW, 150, 78, 188);
    expect_text(accent_text, ORDINARY_VIEW, 218, 143, 255);
    expect_background(DARK16(0x18), DARK16(0x18), DARK16(0x18), 0x18c3);
    /* Search uses white ink on the dark field and retains coloured labels. */
    expect_text(accent_text, RES_Search_Input_Text, 0x31, 0x85, 0xd0);
    expect_text(black, RES_Search_Input_Text, 255, 255, 255);
    expect_text(dim_text, RES_Search_Input_Text, 255, 255, 255);

    /* Pink, Red, Orange, Green: the accent text presets, light and dark. */
    static const struct {
        const char *label;
        uint8_t light[3], dark[3];
    } presets[] = {
        {"Pink", {196, 30, 86}, {255, 100, 145}},
        {"Red", {208, 32, 40}, {255, 105, 97}},
        {"Orange", {184, 72, 0}, {255, 159, 10}},
        {"Green", {57, 126, 25}, {95, 209, 42}},
    };

    for (unsigned i = 0; i < 4; i++) {
        unsigned a = ACCENT_FIRST;
        while (strcmp(rv_text(NULL, accent_labels[a]), presets[i].label))
            a++;
        style_set_accent(a);
        set_dark(0);
        expect_text(accent_text, ORDINARY_VIEW, presets[i].light[0],
                    presets[i].light[1], presets[i].light[2]);
        set_dark(1);
        expect_text(accent_text, ORDINARY_VIEW, presets[i].dark[0], presets[i].dark[1],
                    presets[i].dark[2]);
    }
    /* Every accent-following role takes the accent's slot: Red's wash on dark. */
    {
        unsigned a = ACCENT_FIRST;
        while (strcmp(rv_text(NULL, accent_labels[a]), "Red"))
            a++;
        style_set_accent(a);
        set_dark(1);
        const uint8_t *wash = style_color(RVT_ROLE_ACCENT_WASH);
        assert(wash[0] == 71 && wash[1] == 28 && wash[2] == 30);
        /* Every palette slot replaces a role. */
        for (unsigned slot = 0; slot < RVT_ACCENT_SLOTS; slot++) {
            int found = 0;
            for (unsigned role = 0; role < RVT_ROLES; role++)
                found |= accent_slot[role] == slot + 1;
            assert(found);
        }
    }
    /* Mono is Classic's text on its background, with the other appearance's title bar. */
    {
        unsigned a = ACCENT_FIRST;
        while (strcmp(rv_text(NULL, accent_labels[a]), "Mono"))
            a++;
        style_set_accent(a);
        set_dark(0);
        assert(!memcmp(style_color(RVT_ROLE_SELECTION), "\x00\x00\x00", 3));
        assert(!memcmp(style_color(RVT_ROLE_ON_ACCENT), "\xff\xff\xff", 3));
        assert(!memcmp(style_color(RVT_ROLE_SELECTION_START), "\x2f\x2f\x2f", 3));
        set_dark(1);
        assert(!memcmp(style_color(RVT_ROLE_ACCENT_TEXT), "\xe8\xe8\xe8", 3));
        assert(!memcmp(style_color(RVT_ROLE_ON_ACCENT), "\x18\x18\x18", 3));
        assert(!memcmp(style_color(RVT_ROLE_SELECTION_END), "\xa4\xa4\xa4", 3));
    }
    /* An accent past the list is Theme Default. */
    style_set_accent(ACCENTS);
    assert(style_accent() == ACCENT_DEFAULT);
    set_dark(0);
}

static void theme_mapping(void)
{
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t sepia[RVT_ROLES][3] = {
        [RVT_ROLE_BACKGROUND] = {250, 240, 220},
        [RVT_ROLE_TEXT] = {60, 40, 20},
        [RVT_ROLE_ACCENT_FILL] = {160, 80, 30},
        [RVT_ROLE_ACCENT_TEXT] = {140, 70, 20},
        [RVT_ROLE_ON_ACCENT] = {20, 10, 0},
        [RVT_ROLE_SELECTION] = {160, 80, 30},
        [RVT_ROLE_COVER_BORDER] = {120, 100, 80},
    };
    static const uint8_t orange[RVT_ACCENT_SLOTS][3] = {
        [RVT_SLOT_ACCENT_FILL] = {190, 76, 0}, [RVT_SLOT_ACCENT_TEXT] = {255, 159, 10},
        [RVT_SLOT_SELECTION] = {190, 76, 0},   [RVT_SLOT_ON_ACCENT] = {255, 255, 255},
        [RVT_SLOT_ICON_TINT] = {255, 159, 10},
    };
    prefix_custom(prefix, sepia, RVT_FLAG_FLAT_NOW_PLAYING, RVT_ACCENT_ORANGE, orange);
    style_set(prefix, 1);
    tint_refresh();
    /* A theme's colours hold in both appearances. */
    for (int dark = 0; dark < 2; dark++) {
        set_dark(dark);
        expect_fill(white, 250, 240, 220);
        expect_fill(light_gray, 250 - 17, 240 - 17, 220 - 17);
        expect_fill(pale_gray, 250 - 79, 240 - 79, 220 - 79);
        expect_fill(below_gray, 0xaf, 0xaf, 0xaf);
        expect_fill(cover_border, 120, 100, 80);
        expect_fill(accent_fill, 160, 80, 30);
        expect_text(black, ORDINARY_VIEW, 60, 40, 20);
        expect_text(dim_text, ORDINARY_VIEW, 60 + 128, 40 + 128, 20 + 128);
        expect_text(light_text, ORDINARY_VIEW, 0x81, 0x81, 0x81);
        expect_text(accent_fill, ORDINARY_VIEW, 160, 80, 30);
        expect_text(accent_text, ORDINARY_VIEW, 140, 70, 20);
        /* Selected-row text follows on_accent by pointer; other white text
         * takes the text role on this light background. */
        expect_text(Palette_White, ORDINARY_VIEW, 20, 10, 0);
        expect_text(white, ORDINARY_VIEW, 60, 40, 20);
        expect_text(light_gray, ORDINARY_VIEW, 0xee, 0xee, 0xee);
        expect_background(DARK16(250), DARK16(240), DARK16(220),
                          (31u << 11) | (60u << 5) | 27u);
        /* Retained-light views stay unmapped. */
        expect_text(black, RES_Settings_DateTime_NumericDay, 0, 0, 0);
        expect_text(Palette_White, RES_Settings_DateTime_NumericDay, 255, 255, 255);
        assert(stock_background(RES_NowPlaying_White_Background_View) &&
               !stock_background(ORDINARY_VIEW));
        /* A view drawn inside another's background fill gives the outer
         * rule back. */
        int outer = enter_background(RES_NowPlaying_White_Background_View);
        assert(!outer && stock_fill);
        int inner = enter_background(ORDINARY_VIEW);
        assert(inner && !stock_fill);
        stock_fill = inner;
        assert(stock_fill);
        stock_fill = outer;
        assert(!stock_fill);
        /* A fill onto a coverage mask keeps its colour: white clears a text
         * bitmap; onto a pixel surface it is mapped. */
        static uint8_t surface[0x20];
        uint8_t mapped[4];
        *(uint16_t *)(surface + Surface_format) =
            BMapFormat_Mask8 | BMapFormat_ByteSwapped;
        assert(fill_color(surface, white, mapped) == white);
        *(uint16_t *)(surface + Surface_format) = BMapFormat_Mask4;
        assert(fill_color(surface, white, mapped) == white);
        *(uint16_t *)(surface + Surface_format) = BMapFormat_RGB565;
        assert(fill_color(surface, white, mapped) == mapped && mapped[0] == 250);
        *(uint16_t *)(surface + Surface_format) = BMapFormat_Indexed8;
        assert(fill_color(surface, white, mapped) == mapped);
    }
    /* Accents on a theme use its authored palette, icon tint included. */
    unsigned a = ACCENT_FIRST;
    while (strcmp(rv_text(NULL, accent_labels[a]), "Orange"))
        a++;
    style_set_accent(a);
    expect_fill(accent_fill, 190, 76, 0);
    expect_text(accent_text, ORDINARY_VIEW, 255, 159, 10);
    expect_fill(white, 250, 240, 220);
    assert(style_color(RVT_ROLE_ICON_TINT)[0] == 255 &&
           style_color(RVT_ROLE_ICON_TINT)[1] == 159);
    style_set_accent(ACCENT_DEFAULT);
    expect_fill(accent_fill, 160, 80, 30);
    assert(!style_color(RVT_ROLE_ICON_TINT)[0]); /* the prefix's own, zero here */

    /* A dark theme inverts the stock shades and clamps the channels. */
    static const uint8_t night[RVT_ROLES][3] = {
        [RVT_ROLE_BACKGROUND] = {250, 10, 40},
        [RVT_ROLE_TEXT] = {255, 250, 100},
        [RVT_ROLE_ACCENT_FILL] = {160, 80, 30},
        [RVT_ROLE_ACCENT_TEXT] = {140, 70, 20},
        [RVT_ROLE_ON_ACCENT] = {20, 10, 0},
        [RVT_ROLE_SELECTION] = {160, 80, 30},
        [RVT_ROLE_COVER_BORDER] = {120, 100, 80},
    };
    prefix_custom(prefix, night, 0, 0, NULL);
    style_set(prefix, 1);
    tint_refresh();
    set_dark(0);
    expect_fill(white, 250, 10, 40);
    expect_fill(pale_gray, 255, 10 + 19, 40 + 19);
    expect_text(black, ORDINARY_VIEW, 255, 250, 100);
    expect_text(dim_text, ORDINARY_VIEW, 255 - 64, 250 - 64, 100 - 64);
    expect_text(white, ORDINARY_VIEW, 255, 255,
                255); /* a dark background keeps white */
    expect_background(DARK16(250), DARK16(10), DARK16(40),
                      (31u << 11) | (2u << 5) | 5u);
    style_reset();
    set_dark(0);
    expect_fill(white, 255, 255, 255);
}

/* Bar labels: the highlighted one takes on_accent whenever anything is
 * themed; the others take the colour derived from the well art under a
 * theme. Without a theme the Now Playing bar's highlighted label takes the
 * accent text colour. Under Dark it takes the accent fill made darker, down to
 * a brightness cap, or the background under Mono. The stock look keeps it. The
 * bar's other labels follow the well under Dark. */
static void bar_mapping(void)
{
    static const uint8_t native[] = {255, 255, 255, 201};
    static const uint8_t blue[] = {10, 120, 210, 255}, gray[] = {60, 60, 60, 255};
    static const uint8_t black_rgba[4] = {0, 0, 0, 255};
    uint8_t prefix[RVT_STYLE_BYTES], shaded[4];
    style_reset();
    set_dark(0);
    tint_refresh();
    expect_bar(blue, BAR_SELECTED, WELL_NOW_PLAYING, 10, 120, 210);
    style_set_accent(ACCENT_FIRST +
                     7); /* Purple on Classic: white on_accent, stock wells */
    tint_refresh();
    expect_bar(native, BAR_SELECTED, WELL_BLACK, 255, 255, 255);
    expect_bar(native, BAR_LABEL, WELL_BLACK, 255, 255, 255);
    expect_bar(native, BAR_OTHER, WELL_WHITE, 255, 255, 255);
    assert(!tint_well_letter_color(WELL_BLACK));
    const uint8_t *label = style_color(RVT_ROLE_ACCENT_TEXT);
    expect_bar(blue, BAR_SELECTED, WELL_NOW_PLAYING, label[0], label[1], label[2]);
    expect_bar(gray, BAR_LABEL, WELL_NOW_PLAYING, 60, 60, 60);
    /* Bitmap 1's centre is light, so the dark background role. */
    set_dark(1);
    tint_refresh();
    const uint8_t *background = style_color(RVT_ROLE_BACKGROUND);
    expect_bar(gray, BAR_LABEL, WELL_NOW_PLAYING, background[0], background[1],
               background[2]);
    color_mix(shaded, style_color(RVT_ROLE_ACCENT_FILL), black_rgba,
              NOW_PLAYING_LABEL_SHADE);
    expect_bar(blue, BAR_SELECTED, WELL_NOW_PLAYING, shaded[0], shaded[1], shaded[2]);
    assert(!tint_well_letter_color(WELL_WHITE) && !tint_well_letter_color(WELL_BLACK));
    style_set_accent(ACCENTS - 1); /* Mono */
    expect_bar(blue, BAR_SELECTED, WELL_NOW_PLAYING, background[0], background[1],
               background[2]);
    /* Yellow's fill is too bright for the plain shade: it goes down to the cap. */
    style_set_accent(ACCENT_FIRST + 3);
    unsigned yellow =
        (unsigned)color_brightness(style_color(RVT_ROLE_ACCENT_FILL)) >> 8;
    assert(yellow * (255 - NOW_PLAYING_LABEL_SHADE) > NOW_PLAYING_LABEL_MAX * 255);
    uint8_t mapped[4];
    const uint8_t *capped = map_bar_label(blue, BAR_SELECTED, WELL_NOW_PLAYING, mapped);
    unsigned capped_brightness = (unsigned)color_brightness(capped) >> 8;
    assert(capped_brightness <= NOW_PLAYING_LABEL_MAX &&
           capped_brightness + 2 >= NOW_PLAYING_LABEL_MAX);
    assert(capped[3] == blue[3]);
    set_dark(0);
    tint_refresh();
    style_set_accent(ACCENT_DEFAULT);
    /* Under a theme the wells' letters contrast with the well art: bitmap 1's
     * centre is the light colour, so the dark text role. */
    static const uint8_t sepia[RVT_ROLES][3] = {
        [RVT_ROLE_BACKGROUND] = {250, 240, 220},
        [RVT_ROLE_TEXT] = {60, 40, 20},
        [RVT_ROLE_ACCENT_FILL] = {160, 80, 30},
        [RVT_ROLE_ACCENT_TEXT] = {140, 70, 20},
        [RVT_ROLE_ON_ACCENT] = {20, 10, 0},
        [RVT_ROLE_SELECTION] = {160, 80, 30},
        [RVT_ROLE_COVER_BORDER] = {120, 100, 80},
    };
    prefix_custom(prefix, sepia, 0, 0, NULL);
    style_set(prefix, 1);
    tint_refresh();
    for (unsigned well = 0; well < WELLS; well++) {
        expect_bar(native, BAR_SELECTED, well, 20, 10, 0);
        expect_bar(native, BAR_LABEL, well, 60, 40, 20);
        expect_bar(native, BAR_OTHER, well, 255, 255, 255);
    }
    assert(!tint_well_letter_color(WELLS));
    /* The Search field text follows the field art the same way; the caret's
     * accent blue takes accent_text like any other text. */
    expect_text(black, RES_Search_Input_Text, 60, 40, 20);
    expect_text(dim_text, RES_Search_Input_Text, 60, 40, 20);
    expect_text(accent_text, RES_Search_Input_Text, 140, 70, 20);
    /* Labels over listed art take the contrast colour, also over the
     * white-text mapping; other views do not. */
    static const uint8_t status[] = {0xd3, 0xd3, 0xd3, 255};
    expect_text(status, RES_StatusBar_Title_Text, 60, 40, 20);
    expect_text(white, RES_StatusBar_Title_Text, 60, 40, 20);
    expect_text(status, ORDINARY_VIEW, 0xd3, 0xd3, 0xd3);
    /* Clear art keeps the stock colour. */
    uint8_t *center = catalog_data(PALETTED) + at_data(PALETTED) + 3;
    *center = 0;
    tint_refresh();
    assert(!tint_field_text_color() && !tint_well_letter_color(WELL_WHITE) &&
           !tint_contrast_text_color(RES_StatusBar_Title_Text));
    expect_text(status, RES_StatusBar_Title_Text, 0xd3, 0xd3, 0xd3);
    expect_text(dim_text, RES_Search_Input_Text, 60 + 128, 40 + 128, 20 + 128);
    *center = 255;
    tint_refresh();
    /* Calendar days: the shown month's on the active cell's contrast colour,
     * a neighbouring month's mixed halfway toward the cell, weekday names
     * halfway toward the page, the selected day in on_accent. */
    uint8_t out[4], half[4];
    expect_day(black, 60, 40, 20);
    static const uint8_t light_rgba[4] = {240, 244, 247,
                                          255}; /* LIGHT, read out of BGRA */
    color_mix(half, style_color(RVT_ROLE_TEXT), light_rgba, 128);
    expect_day(inactive_day, half[0], half[1], half[2]);
    color_mix(half, style_color(RVT_ROLE_TEXT), style_color(RVT_ROLE_BACKGROUND), 128);
    assert(tint_calendar_text_color(CALENDAR_HEADER, out) == out &&
           !memcmp(out, half, 4));
    assert(!tint_calendar_text_color(CALENDAR_HILITE, out));
    expect_day(white, 20, 10, 0);
    /* Classic keeps every native colour. */
    style_reset();
    expect_day(black, 0, 0, 0);
    expect_day(white, 255, 255, 255);
    assert(!tint_calendar_text_color(CALENDAR_HEADER, out) && !tint_field_text_color());
    expect_text(black, RES_Search_Input_Text, 0, 0, 0);
    /* Under Dark the days contrast with the cells; the weekday names keep
     * their colour. Accent art puts the selected day in on_accent. */
    set_dark(1);
    tint_refresh();
    const uint8_t *day = tint_calendar_text_color(CALENDAR_ACTIVE, out);
    assert(day);
    expect_day(black, day[0], day[1], day[2]);
    assert(!tint_calendar_text_color(CALENDAR_HEADER, out));
    expect_day(white, 255, 255, 255);
    style_set_accent(ACCENT_FIRST + 7);
    const uint8_t *on_accent = style_color(RVT_ROLE_ON_ACCENT);
    expect_day(white, on_accent[0], on_accent[1], on_accent[2]);
    style_set_accent(ACCENT_DEFAULT);
    set_dark(0);
    tint_refresh();
    /* The screen lock digit with focus sits on the focus box, on either lock
     * screen. */
    focused_digit = 2;
    assert(focused_lock_digit(RES_LockScreen_TumblerDigit0_View + 2));
    assert(!focused_lock_digit(RES_LockScreen_TumblerDigit0_View + 1));
    assert(focused_lock_digit(RES_VolumeLimitLockScreen_TumblerDigit0_View + 2));
    assert(!focused_lock_digit(ORDINARY_VIEW));
    focused_digit = 0;

    uint8_t value[View_bytes] = {0};
    assert(!focused_picker_value(RES_DateTimePicker_Value1, value));
    RV_FIELD(value, View_parent, void *) = picker;
    for (unsigned focus = 0; focus < 3; focus++) {
        RV_FIELD(selection_view, View_bounds + Rect_left, int32_t) = 166 + 47 * focus;
        for (unsigned i = 0; i < 3; i++) {
            RV_FIELD(value, View_bounds + Rect_left, int32_t) = 166 + 47 * i;
            assert(focused_picker_value(RES_DateTimePicker_Value1 + i, value) ==
                   (i == focus));
        }
    }
    assert(!focused_picker_value(ORDINARY_VIEW, value));
}

/* The calendar cell's bluish grey takes another hue: the stock accent fill
 * becomes the new hue at its own brightness, a neutral grey stays, and a grey
 * accent leaves a grey. */
static void retint_contracts(void)
{
    static const uint8_t red[4] = {208, 32, 40, 255}, black_rgba[4] = {0, 0, 0, 255};
    uint8_t stock_blue[4] = {197, 108, 35, 255}, gray[4] = {128, 128, 128, 255},
            cell[4] = {165, 146, 125, 255};
    retint(stock_blue, red);
    assert(stock_blue[2] == 237 && stock_blue[1] == 62 && stock_blue[0] == 70);
    retint(gray, red);
    assert(gray[0] == 128 && gray[1] == 128 && gray[2] == 128);
    retint(cell, black_rgba);
    assert(cell[0] == cell[1] && cell[1] == cell[2] && cell[3] == 255);
}

/* The tile loses its reflection, unless the theme has art for it. */
static void flat_icon_contracts(void)
{
    static struct built b;
    static uint8_t art[TILE_BYTES - HEADER - 4];
    uint8_t prefix[RVT_STYLE_BYTES];
    uint32_t assets[BITMAP_WORDS];
    const uint8_t *row = catalog_data(ICON_TILE) + HEADER + 12;
    prefix_plain(prefix);
    build_file_at(&b, "test", "Test", NULL, 0, NULL, 0, NULL, prefix);
    assert(apply(&b, assets) && !bit_test(assets, ICON_TILE) && bank_is_stock());
    prefix[RVT_STYLE_FLAGS] = RVT_FLAG_FLAT_ICONS;
    build_file_at(&b, "test", "Test", NULL, 0, NULL, 0, NULL, prefix);
    assert(apply(&b, assets) && bit_test(assets, ICON_TILE) && !bit_test(assets, MASK));
    for (unsigned y = 0; y < 121; y++, row += 156)
        for (unsigned x = 0; x < 78; x++)
            assert(le16(row + x * 2) == (y >= 78));
    reset_bank();
    memcpy(art, stock_bank + AT_TILE + HEADER + 4, sizeof art);
    struct rec own = pixels(ICON_TILE, art);
    build_file_at(&b, "test", "Test", NULL, 0, &own, 1, NULL, prefix);
    assert(apply(&b, assets) && bit_test(assets, ICON_TILE) && bank_is_stock());
}

/* Greys stay as shades of the role, also after another accent and a highlight. */
static void shade_contracts(void)
{
    uint8_t prefix[RVT_STYLE_BYTES], *tint = prefix + RVT_STYLE_TINTS;
    static const uint8_t roles[RVT_ROLES][3] = {[RVT_ROLE_ON_ACCENT] = {200, 0, 100},
                                                [RVT_ROLE_ICON_TINT] = {100, 20, 0}};
    static const uint8_t icon[4] = {0, 20, 100, 77}, light[4] = {255, 255, 255, 255};
    uint8_t *entry = catalog_data(SECOND) + at_data(SECOND);
    uint8_t *pixel = catalog_data(ARGB) + HEADER;
    prefix_custom(prefix, roles, 0, 0, NULL);
    tint[SECOND] = (RVT_TINT_ROLE + RVT_ROLE_ICON_TINT) | RVT_TINT_SHADED;
    tint[ARGB] = (RVT_TINT_ROLE + RVT_ROLE_ICON_TINT) | RVT_TINT_SHADED;
    memcpy(entry, (uint8_t[]){128, 128, 128, 77, 255, 255, 255, 255}, 8);
    memcpy(pixel, (uint8_t[]){0, 0, 0, 255, 64, 64, 64, 9}, 8);
    style_set(prefix, 1);
    tint_note_shades(tint);
    for (int i = 0; i < 2; i++) {
        tint_refresh();
        assert(!memcmp(entry, icon, 4) && !memcmp(entry + 4, light, 4));
        assert(!memcmp(pixel, (uint8_t[]){0, 0, 0, 255}, 4));
        assert(abs(pixel[6] - 50) <= 1 && abs(pixel[5] - 10) <= 1 && !pixel[4] &&
               pixel[7] == 9);
    }
    paint(SECOND, style_color(RVT_ROLE_ON_ACCENT));
    assert(!memcmp(entry, (uint8_t[]){100, 0, 200, 77}, 4) &&
           !memcmp(entry + 4, light, 4));
    /* Without the greys the role covers all of it. */
    tint_note_shades(NULL);
    tint_refresh();
    assert(!shades && !memcmp(entry, icon, 4) && !memcmp(entry + 4, icon, 3));
    style_reset();
    reset_bank();
}

/* Tinted art: a highlighted view draws a tinted paletted bitmap in on_accent
 * and puts the tint back; tinted ARGB art keeps its tint; masks are coloured
 * while drawing; an unknown bitmap takes the icon tint role under a theme. */
static void tint_contracts(void)
{
    uint8_t prefix[RVT_STYLE_BYTES], tint[RVT_CATALOG_MAX] = {0};
    static const uint8_t roles[RVT_ROLES][3] = {
        [RVT_ROLE_BACKGROUND] = {1, 2, 3},      [RVT_ROLE_TEXT] = {4, 5, 6},
        [RVT_ROLE_ACCENT_FILL] = {7, 8, 9},     [RVT_ROLE_ACCENT_TEXT] = {40, 50, 60},
        [RVT_ROLE_ON_ACCENT] = {88, 0, 0},      [RVT_ROLE_SELECTION] = {11, 12, 13},
        [RVT_ROLE_COVER_BORDER] = {14, 15, 16}, [RVT_ROLE_ICON_TINT] = {10, 20, 30},
    };
    tint[MASK] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    tint[SECOND] = RVT_TINT_ROLE + RVT_ROLE_ICON_TINT;
    tint[ARGB] = RVT_TINT_ROLE + RVT_ROLE_SELECTION;
    tint[WIDE] = RVT_TINT_ROLE + RVT_ROLE_TEXT;
    prefix_custom(prefix, roles, 0, 0, NULL);
    memcpy(prefix + RVT_STYLE_TINTS, tint, RVT_CATALOG_MAX);
    style_set(prefix, 1);
    tint_refresh();
    assert(!memcmp(catalog_data(SECOND) + at_data(SECOND), (uint8_t[]){30, 20, 10, 255},
                   4));
    assert(!memcmp(catalog_data(ARGB) + HEADER, (uint8_t[]){13, 12, 11, 255}, 4) &&
           catalog_data(ARGB)[HEADER + 31] == 0);
    /* Views and contexts as the hooks see them. */
    static uint8_t view[0x200], context[0x40], bitmap[0x100], foreign[0x20],
        other_context[0x40];
    const uint8_t *pixels = catalog_data(SECOND) + HEADER;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    uint8_t *bitmap_p = bitmap;
    memcpy(context + GraphicsContext_bitmap, &bitmap_p, sizeof bitmap_p);
    uint8_t *context_p = context;
    memcpy(view + BitmapView_context, &context_p, sizeof context_p);
    assert(tint_mask_color(view)[0] == 10);
    *(uint32_t *)(view + View_flags) = ViewFlags_Highlighted;
    assert(tint_mask_color(view)[0] == 88);
    tint_highlight_begin(view, context);
    assert(catalog_data(SECOND)[at_data(SECOND) + 2] == 88 &&
           catalog_data(SECOND)[at_data(SECOND) + 6] == 88);
    tint_highlight_end();
    assert(catalog_data(SECOND)[at_data(SECOND) + 2] == 10);
    /* A blit inside the two halves of another: the first asset stays the
     * highlighted one and the second keeps its tint. */
    static uint8_t wide_bitmap[0x20], wide_context[0x40];
    const uint8_t *wide_pixels = catalog_data(WIDE) + HEADER;
    memcpy(wide_bitmap + Bitmap_pixels, &wide_pixels, sizeof wide_pixels);
    uint8_t *wide_bitmap_p = wide_bitmap;
    memcpy(wide_context + GraphicsContext_bitmap, &wide_bitmap_p, sizeof wide_bitmap_p);
    uint8_t wide_tinted[4];
    memcpy(wide_tinted, catalog_data(WIDE) + at_data(WIDE), 4);
    tint_highlight_begin(view, context);
    tint_highlight_begin(view, wide_context);
    assert(highlighted == SECOND + 1 &&
           !memcmp(catalog_data(WIDE) + at_data(WIDE), wide_tinted, 4));
    tint_highlight_end();
    assert(catalog_data(SECOND)[at_data(SECOND) + 2] == 10 && !highlighted);
    tint_highlight_begin(view, wide_context);
    assert(highlighted == WIDE + 1 && catalog_data(WIDE)[at_data(WIDE) + 2] == 88);
    tint_highlight_end();
    assert(!memcmp(catalog_data(WIDE) + at_data(WIDE), wide_tinted, 4));
    /* A pointer into a bitmap's middle and a bitmap outside the bank are no
     * catalog bitmap: an extension's own icon, drawn in the icon tint role. */
    pixels = catalog_data(SECOND) + HEADER + 4;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    assert(tint_mask_color(view)[0] == 88);
    pixels = foreign;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    assert(tint_mask_color(view)[0] == 88);
    *(uint32_t *)(view + View_flags) = 0;
    assert(tint_mask_color(view)[0] == 10);
    /* On an accent-coloured tile the Settings icons take on_accent. */
    int32_t *size = (int32_t *)(bitmap + Bitmap_bounds);
    size[2] = ICON_HEIGHT, size[3] = ICON_WIDTH;
    assert(tint_mask_color(view)[0] == 10);
    prefix[RVT_STYLE_FLAGS] = RVT_FLAG_ICONS_ON_ACCENT;
    style_set(prefix, 1);
    assert(tint_mask_color(view)[0] == 88);
    size[2] = size[3] = 12;
    assert(tint_mask_color(view)[0] == 10);
    prefix[RVT_STYLE_FLAGS] = 0;
    style_set(prefix, 1);
    pixels = catalog_data(PALETTED) + HEADER;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    assert(!tint_mask_color(view));
    /* ARGB art is not rewritten for a highlight. */
    pixels = catalog_data(ARGB) + HEADER;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    *(uint32_t *)(view + View_flags) = ViewFlags_Highlighted;
    tint_highlight_begin(view, context);
    assert(catalog_data(ARGB)[HEADER + 2] == 11);
    tint_highlight_end();
    /* A calendar marker turns on_accent over the selected day's cell art only. */
    static uint8_t cell[0x200];
    pixels = catalog_data(SECOND) + HEADER;
    memcpy(bitmap + Bitmap_pixels, &pixels, sizeof pixels);
    memcpy(cell + CalendarDayCell_art, &context_p, sizeof context_p);
    const uint8_t *hilite = catalog_data(CELL) + HEADER;
    static uint8_t hilite_bitmap[0x20];
    memcpy(hilite_bitmap + Bitmap_pixels, &hilite, sizeof hilite);
    uint8_t *hilite_p = hilite_bitmap;
    memcpy(other_context + GraphicsContext_bitmap, &hilite_p, sizeof hilite_p);
    uint8_t *other_p = other_context;
    memcpy(cell + CalendarDayCell_art, &other_p, sizeof other_p);
    tint_marker_highlight_begin(cell, context);
    assert(catalog_data(SECOND)[at_data(SECOND) + 2] == 88);
    tint_highlight_end();
    memcpy(cell + CalendarDayCell_art, &context_p, sizeof context_p);
    tint_marker_highlight_begin(cell, context);
    assert(catalog_data(SECOND)[at_data(SECOND) + 2] == 10);
    tint_highlight_end();
    style_reset();
    assert(!tint_mask_color(view));
    reset_bank();
}

/* A flat look copies only a 128 by 128 RGB565 image with packed rows into the
 * colour buffer and skips the edge lines; any other image, or a look without
 * the flag under Theme, keeps the stock drawing. The copy itself needs the 32-bit Bitmap
 * layout (the pixel pointer and the stride overlap on a 64-bit host), so the
 * emulator covers it. */
static void cover_contracts(void)
{
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    int32_t bounds[4] = {0, 0, 128, 128};
    memcpy(cover_image + Bitmap_bounds, bounds, sizeof bounds);
    *(uint16_t *)(cover_image + Bitmap_format) = BMapFormat_RGB565;
    *(uint32_t *)(cover_image + Bitmap_stride) = 256;
    assert(copyable(cover_image));
    *(uint32_t *)(cover_image + Bitmap_stride) = 512;
    assert(!copyable(cover_image));
    *(uint32_t *)(cover_image + Bitmap_stride) = 256;
    *(uint16_t *)(cover_image + Bitmap_format) = BMapFormat_BGRA8888;
    assert(!copyable(cover_image));
    *(uint16_t *)(cover_image + Bitmap_format) = BMapFormat_RGB565;
    bounds[2] = 100;
    memcpy(cover_image + Bitmap_bounds, bounds, sizeof bounds);
    assert(!copyable(cover_image));
    prefix_custom(prefix, roles, RVT_FLAG_FLAT_NOW_PLAYING, 0, NULL);
    style_set(prefix, 1);
    assert(flat_cover_edge_lines(2, NULL) == 0);
    drawing_view =
        &cover_view; /* inside the view's draw, but the image is not copyable */
    assert(flat_cover_renderer_draw(1, NULL) == 0x600d && passed[0] == 1);
    drawing_view = NULL;
    assert(flat_cover_renderer_draw(1, NULL) == 0x600d);
    style_reset();
    assert(flat_cover_renderer_draw(1, NULL) == 0x600d &&
           flat_cover_edge_lines(2, NULL) == 0x600d);
    /* The setting over the look: Tilted keeps the stock draw under a flat
     * theme, Flat copies under stock, Theme follows the flag again. */
    flat_cover_set(NP_COVER_FLAT);
    assert(flat_cover_flat() && flat_cover_edge_lines(2, NULL) == 0);
    style_set(prefix, 1);
    flat_cover_set(NP_COVER_TILTED);
    assert(!flat_cover_flat() && flat_cover_edge_lines(2, NULL) == 0x600d);
    flat_cover_set(NP_COVER_THEME);
    assert(flat_cover_flat());
    style_reset();
    assert(!flat_cover_flat());
}

/* Three covers: a loaded cover, the placeholder, and one without a reflection. What
 * GL and the maker of the reflections are called with. */
static uint8_t gl_context[GLContext_textures + 8];
static uint8_t textures[4][16];
static uint8_t cover_texels[2][COVER_BYTES], reflection_texels[COVER_BYTES / 2];
static uint8_t placeholder[BMap_payload + COVER_BYTES];
static int placeholder_missing, refreshes;
static int32_t gl_clear[4];
static int clears_set, reflections_made;

void glClearColorx(int32_t red, int32_t green, int32_t blue, int32_t alpha)
{
    gl_clear[0] = red, gl_clear[1] = green, gl_clear[2] = blue, gl_clear[3] = alpha;
    clears_set++;
}

void *eglGetCurrentContext(void)
{
    return gl_context;
}

void *GLTextureMap_GetOrCreate(void *map, uint32_t name)
{
    assert(map == gl_context + GLContext_textures && name && name <= 4);
    return textures[name - 1];
}

void ArtworkReflection_GenerateRGB565(const void *reflection, const void *cover)
{
    const struct picture *to = reflection, *from = cover;
    assert(from->pixels == cover_texels[0] || from->pixels == cover_texels[1]);
    assert(from->width == 128 && from->height == 128);
    assert(to->pixels == reflection_texels && to->width == 128 && to->height == 64);
    reflections_made++;
}

void GLAlbumArtView_Refresh(void *view)
{
    assert(view);
    refreshes++;
}

void *UI_GetResourceService(void)
{
    return placeholder;
}

void *ResourceService_GetResource(void *service, uint32_t type, uint32_t id)
{
    assert(service == placeholder && type == Resource_BMap &&
           id == RES_CoverFlow_Proxy_Image);
    return placeholder_missing ? NULL : placeholder;
}

/* After a look change the open screen gets the new background once. Now Playing loads
 * its cover again. In Cover Flow the reflections are made again from the covers, and
 * only the covers with the placeholder get its new pixels. */
static void cover_background_contracts(void)
{
    static uint8_t view[CoverFlowView_list + 16], covers[3][CoverFlowCover_bytes];
    static uint8_t renderers[3][ArtworkRenderer_bytes + 8],
        names[4][ArtworkTexture_bytes];
    static uint8_t art_view[16];
    static const uint8_t roles[RVT_ROLES][3] = {{0, 128, 255}};
    void *const texels[4] = {cover_texels[0], cover_texels[1], reflection_texels, NULL};
    uint8_t prefix[RVT_STYLE_BYTES];
    for (uint32_t i = 0; i < 4; i++) {
        RV_FIELD(names[i], ArtworkTexture_name, uint32_t) = i + 1;
        RV_FIELD(textures[i], GLTexture_texels, void *) = texels[i];
        RV_FIELD(textures[i], GLTexture_width_log2, uint32_t) = 7;
        RV_FIELD(textures[i], GLTexture_height_log2, uint32_t) = i < 2 ? 7 : 6;
    }
    for (int i = 0; i < 3; i++) {
        RV_FIELD(renderers[i], ArtworkRenderer_front_texture, void *) =
            names[i < 2 ? !i : 0];
        RV_FIELD(renderers[i], ArtworkRenderer_reflection_texture, void *) =
            names[i < 2 ? 2 : 3];
        RV_FIELD(covers[i], CoverFlowCover_renderer, void *) = renderers[i];
        RV_FIELD(covers[i], CoverFlowCover_next, void *) = i < 2 ? covers[i + 1] : NULL;
    }
    uint8_t *pixels = placeholder + BMap_payload;
    memset(pixels, 0x11, COVER_BYTES);
    memset(cover_texels[0], 0x11, COVER_BYTES);
    memset(cover_texels[1], 0x11, COVER_BYTES);
    cover_texels[1][COVER_BYTES - 1] = 0x12;

    cover_background_view(art_view);
    assert(clears_set == 1 && refreshes == 1);
    for (int i = 0; i < 4; i++)
        assert(gl_clear[i] == 0x10000);
    cover_background_view(art_view);
    assert(clears_set == 1 && refreshes == 1);
    prefix_custom(prefix, roles, 0, 0, NULL);
    style_set(prefix, 1);
    assert(render_bind(1));
    cover_background_view(art_view);
    assert(clears_set == 2 && refreshes == 2);
    assert(gl_clear[0] == 0 && gl_clear[1] == 0x8080 && gl_clear[2] == 0x10000 &&
           gl_clear[3] == 0x10000);

    cover_background_before(); /* no root view yet */
    cover_background_follow();
    flow_view = view;
    cover_background_before(); /* another screen */
    cover_background_follow();
    flow_open = 1;
    cover_background_before(); /* no covers yet */
    cover_background_follow();
    assert(clears_set == 2 && !reflections_made &&
           !RV_FIELD(view, CoverFlowView_redraw, uint8_t));
    RV_FIELD(view, CoverFlowView_list + CoverFlowList_first, void *) = covers[0];
    cover_background_before();
    memset(pixels, 0x22, COVER_BYTES);
    cover_background_follow();
    assert(clears_set == 3 && reflections_made == 2 &&
           RV_FIELD(view, CoverFlowView_redraw, uint8_t) == 1);
    assert(!memcmp(cover_texels[0], pixels, COVER_BYTES));
    for (int i = 0; i < COVER_BYTES; i++)
        assert(cover_texels[1][i] == (i < COVER_BYTES - 1 ? 0x11 : 0x12));
    /* The artwork can change under the same background colour. */
    cover_background_view(art_view);
    cover_background_view(art_view);
    assert(clears_set == 4 && refreshes == 3);
    /* A change without new artwork leaves the covers alone. */
    memset(pixels, 0x33, COVER_BYTES);
    cover_background_follow();
    assert(reflections_made == 4 && cover_texels[0][0] == 0x22);
    placeholder_missing = 1;
    cover_background_before();
    cover_background_follow();
    assert(reflections_made == 6 && cover_texels[0][0] == 0x22);
    placeholder_missing = 0;
    flow_view = NULL;
    flow_open = 0;
    render_bind(0); /* as after a bind that failed: the stock white */
    cover_background_view(art_view);
    assert(clears_set == 7 && gl_clear[0] == 0x10000 && gl_clear[1] == 0x10000);
    style_reset();
}

/* The firmware's tile functions. The test accepts every pixel but those at depth 0.
 * The bits of a row stay set in the rows below it, as in GLTile_TestDepth of the
 * firmware. Its test of spans clears them. */
enum { NEW_DEPTH = 0x7777 };

uint32_t GLTile_TestDepth(void *tile, void *varyings, uint8_t *mask)
{
    (void)varyings;
    uint16_t *depth = RV_FIELD(tile, GLTile_depth, uint16_t *);
    unsigned bits = 0;
    for (int i = 0; i < TILE * TILE; i++) {
        if (depth[i]) {
            depth[i] = NEW_DEPTH;
            bits |= 1u << i % TILE;
        }
        mask[i / TILE] = (uint8_t)bits;
    }
    return bits;
}

uint32_t GLTile_TestDepthSpans(void *tile, void *varyings, const uint16_t *spans,
                               uint8_t *mask)
{
    (void)spans;
    return GLTile_TestDepth(tile, varyings, mask);
}

static void draw_white(void *tile, int32_t *varyings, uint8_t *mask)
{
    uint16_t *row = RV_FIELD(tile, GLTile_color, uint16_t *);
    for (int i = 0; i < TILE * TILE; i++)
        if (mask[i / TILE] >> i % TILE & 1)
            row[i / TILE * COVER_SIDE + i % TILE] = 0xffff;
    memset(varyings, 0, 0x60); /* the firmware steps them in place */
}

/* s and t at the first pixel and their steps, in a picture of 128 by 128 pixels. */
struct pose {
    int32_t s, t, s_right, t_right, t_down;
};

/* The pixels of a white cover on black, and their depths. */
static uint16_t cover_pixels[COVER_SIDE][COVER_SIDE],
    cover_depths[COVER_SIDE][COVER_SIDE];

static uint16_t old_depth(int x, int y)
{
    return (uint16_t)(1 + y / TILE * COVER_SIDE + x); /* another one in each tile */
}

static void draw_cover_tiles(const struct pose *pose, int spans)
{
    static uint8_t tile[0x100];
    int32_t varyings[0x60 / 4];
    RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) = GLTile_TestDepth;
    RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) =
        GLTile_TestDepthSpans;
    RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_white;
    RV_FIELD(tile, GLTile_color_stride, int32_t) = COVER_SIDE;
    next_result = 0x600d;
    assert(begin_draw(tile, NULL) == 0x600d);
    memset(cover_pixels, 0, sizeof cover_pixels);
    for (int top = 0; top < COVER_SIDE; top += TILE)
        for (int left = 0; left < COVER_SIDE; left += TILE) {
            uint16_t depth[TILE * TILE];
            uint8_t mask[TILE];
            for (int i = 0; i < TILE * TILE; i++)
                depth[i] = old_depth(left + i % TILE, top + i / TILE);
            RV_FIELD(tile, GLTile_color, uint16_t *) = &cover_pixels[top][left];
            RV_FIELD(tile, GLTile_depth, uint16_t *) = depth;
            int32_t s = pose->s + left * pose->s_right;
            int32_t t = pose->t + left * pose->t_right + top * pose->t_down;
            const int32_t across[] = {s, 0, s + TILE * pose->s_right, 0};
            const int32_t down[] = {t, pose->t_down, t + TILE * pose->t_right,
                                    pose->t_down};
            memcpy((uint8_t *)varyings + GLTileVaryings_s, across, sizeof across);
            memcpy((uint8_t *)varyings + GLTileVaryings_t, down, sizeof down);
            cover_spans_fn *cover_part =
                RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *);
            cover_all_fn *cover_whole =
                RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *);
            if (spans)
                cover_part(tile, varyings, NULL, mask);
            else
                cover_whole(tile, varyings, mask);
            draw_fn *draw = RV_FIELD(tile, GLTile_draw_function, draw_fn *);
            draw(tile, varyings, mask);
            for (int i = 0; i < TILE * TILE; i++)
                cover_depths[top + i / TILE][left + i % TILE] = depth[i];
        }
}

/* A pixel left out has its old depth, a whole one the new depth. */
static void check_depth(int x, int y)
{
    uint16_t depth = cover_depths[y][x];
    assert(depth == NEW_DEPTH || depth == old_depth(x, y));
    assert(cover_pixels[y][x] || depth == old_depth(x, y));
    int part = (cover_pixels[y][x] >> 11) * 255 / 31;
    assert(part < MOSTLY + 9 || depth == NEW_DEPTH);
    assert(part > MOSTLY - 9 || depth == old_depth(x, y));
}

static void set_theme_radius(int radius)
{
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    uint8_t prefix[RVT_STYLE_BYTES];
    prefix_custom(prefix, roles, 0, 0, NULL);
    prefix[RVT_STYLE_COVER_RADIUS] = (uint8_t)radius;
    style_set(prefix, 1);
    cover_corners_set(CORNERS_THEME);
}

/* The part of a pixel of a turned cover inside the curve, of 31, from 16 by 16
 * samples. The curve ends half a pixel outside. */
static int turned_coverage(const struct pose *pose, int x, int y)
{
    int inside_count = 0;
    double side = curve, turned = (double)form.circle / ROUND_STEPS;
    for (int i = 0; i < 256; i++) {
        double dx = x + (i % 16 - 7.5) / 16, dy = y + (i / 16 - 7.5) / 16;
        double s = pose->s + dx * pose->s_right;
        double t = pose->t + dx * pose->t_right + dy * pose->t_down;
        s = curve - pose->s_right / 2.0 - (s < WHOLE / 2.0 ? s : WHOLE - s);
        t = curve - pose->t_down / 2.0 - (t < WHOLE / 2.0 ? t : WHOLE - t);
        double eased = side * side * side - s * s * s - t * t * t;
        double round = side * (side * side - s * s - t * t);
        inside_count += s <= 0 || t <= 0 || eased * (1 - turned) + round * turned >= 0;
    }
    return inside_count * 31 / 256;
}

static void turned_cover_contracts(void)
{
    rounding = ALL_FOUR;
    turn = TURNED;
    for (int radius = 4; radius <= RVT_COVER_RADIUS_MAX; radius += 4)
        for (int width = 32; width <= 96; width += 32)
            for (int slant = -200; slant <= 200; slant += 100) {
                struct pose pose = {.s_right = WHOLE / width,
                                    .t_right = slant,
                                    .t_down = 640,
                                    .t = slant < 0 ? -slant * width : 0};
                if (!slant)
                    continue;
                pose.s = pose.s_right / 2;
                set_theme_radius(radius);
                curve = WHOLE / COVER_SIDE * cover_corners_reach();
                form.circle = cover_corners_round();
                draw_cover_tiles(&pose, 1);
                for (int y = 0; y < COVER_SIDE; y++)
                    for (int x = 0; x < width; x++) {
                        int32_t t = pose.t + x * slant + y * pose.t_down;
                        if (t < 0 || t > WHOLE)
                            continue;
                        check_depth(x, y);
                        int wanted = turned_coverage(&pose, x, y);
                        assert(abs((cover_pixels[y][x] >> 11) - wanted) <= 7);
                    }
            }
    /* Seen almost from the side, the cover is whole between its corners. */
    for (int width = 3; width < 16; width++) {
        struct pose pose = {.s_right = WHOLE / width, .t_right = 900, .t_down = 512};
        curve = WHOLE / COVER_SIDE * 23;
        form.circle = 0;
        pose.s = pose.s_right / 2;
        draw_cover_tiles(&pose, 0);
        for (int y = 0; y < COVER_SIDE; y++)
            for (int x = 0; x < width; x++) {
                int32_t t = x * pose.t_right + y * pose.t_down;
                if (t > curve && t < WHOLE - curve)
                    assert(cover_pixels[y][x] == 0xffff);
                if (y == 0 && x == 0 && turned_coverage(&pose, x, y) < 16)
                    assert(cover_pixels[y][x] != 0xffff);
            }
    }
}

/* A cover drawn behind the round corner of another shows only outside the corner. */
static void hidden_cover_contracts(void)
{
    static uint8_t tile[0x100];
    for (int slope = -2; slope <= 2; slope++) {
        uint16_t depth[TILE * TILE];
        uint8_t mask[TILE];
        for (int i = 0; i < TILE * TILE; i++)
            depth[i] = i % TILE > 3 + slope * (i / TILE - 3) ? 5 : 0;
        RV_FIELD(tile, GLTile_depth, uint16_t *) = depth;
        apple.all = GLTile_TestDepth;
        assert(cover_all(tile, NULL, mask));
        for (int i = 0; i < TILE * TILE; i++) {
            int shows = i % TILE > 3 + slope * (i / TILE - 3);
            assert((mask[i / TILE] >> i % TILE & 1) == shows);
            assert(depth[i] == (shows ? NEW_DEPTH : 0));
        }
    }
    /* Each half of a depth pair can change independently. A change must
     * never add a pixel omitted from the original mask. */
    static _Alignas(uint32_t) uint16_t depths[TILE * TILE];
    RV_FIELD(tile, GLTile_depth, uint16_t *) = depths;
    for (unsigned changed = 0; changed <= 255; changed++) {
        uint8_t mask[TILE];
        for (int i = 0; i < TILE * TILE; i++)
            depths[i] = (uint16_t)(0x100 + i);
        keep_depth(tile);
        for (int i = 0; i < TILE * TILE; i++)
            if (changed & (1u << (i % TILE)))
                depths[i] ^= 0x8001;
        for (int y = 0; y < TILE; y++)
            mask[y] = (uint8_t)(255u >> y);
        drop_hidden(tile, mask);
        for (int y = 0; y < TILE; y++)
            assert(mask[y] == (changed & (255u >> y)));
    }
    apple.all = NULL;
}

/* A cover drawn later fills the pixels on the curve of the one before it, and they mix
 * both. A nearer cover drawn over them stays. */
static void late_blend_contracts(void)
{
    enum { BEHIND = 0x7800, GREY = 0x8410, RED = 0xf800, NEARER = 5 };

    static uint16_t pixels[COVER_SIDE][COVER_SIDE], depths[COVER_SIDE * COVER_SIDE];
    static uint8_t surface[0x100], tile[0x100];
    static struct late kept[LATE];
    const int step = WHOLE / COVER_SIDE;
    const struct pose pose = {step / 2, step * 9 / 10, step, 0, step};
    turn = 0;
    rounding = ALL_FOUR;
    for (int radius = 4; radius <= RVT_COVER_RADIUS_MAX; radius += 4) {
        set_theme_radius(radius);
        curve = WHOLE / COVER_SIDE * cover_corners_reach();
        form.circle = cover_corners_round();
        draw_cover_tiles(&pose, 0); /* white on black: the part of each pixel */
        RV_FIELD(surface, GameSurface_pixels, uint16_t *) = pixels[0];
        RV_FIELD(surface, GameSurface_depth, uint16_t *) = depths;
        RV_FIELD(surface, GameSurface_width, uint32_t) = COVER_SIDE;
        memset(pixels, 0, sizeof pixels);
        memset(depths, 0xff, sizeof depths);
        RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) = GLTile_TestDepth;
        RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) =
            GLTile_TestDepthSpans;
        RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_white;
        RV_FIELD(tile, GLTile_color_stride, int32_t) = COVER_SIDE;
        RV_FIELD(tile, GLTile_surface, uint8_t *) = surface;
        begin_draw(tile, NULL);
        late = kept;
        collecting = 1;
        for (int i = 0; i < COVER_SIDE * COVER_SIDE / (TILE * TILE); i++) {
            int left = i * TILE % COVER_SIDE, top = i * TILE / COVER_SIDE * TILE;
            int32_t varyings[0x60 / 4], s = pose.s + left * step,
                                        t = pose.t + top * step;
            const int32_t across[] = {s, 0, s + TILE * step, 0};
            const int32_t down[] = {t, step, t, step};
            uint8_t mask[TILE];
            memcpy((uint8_t *)varyings + GLTileVaryings_s, across, sizeof across);
            memcpy((uint8_t *)varyings + GLTileVaryings_t, down, sizeof down);
            RV_FIELD(tile, GLTile_color, uint16_t *) = &pixels[top][left];
            RV_FIELD(tile, GLTile_depth, uint16_t *) =
                surface_depth(surface, left, top);
            cover_all(tile, varyings, mask);
            draw_tile(tile, varyings, mask);
        }
        collecting = 0;
        assert(late_count > 0);
        for (int y = 0; y < COVER_SIDE; y++)
            for (int x = 0; x < COVER_SIDE; x++) {
                uint16_t *depth = surface_depth(surface, x, y);
                assert(*depth == NEW_DEPTH || *depth == 0xffff);
                if (*depth == NEW_DEPTH)
                    continue;
                *depth = y < COVER_SIDE / 2 ? BEHIND : NEARER;
                pixels[y][x] = y < COVER_SIDE / 2 ? GREY : RED;
            }
        corners_blend();
        assert(!late_count);
        for (int y = 0; y < COVER_SIDE; y++)
            for (int x = 0; x < COVER_SIDE; x++) {
                int part = cover_pixels[y][x] >> 11, red = pixels[y][x] >> 11;
                if (y < COVER_SIDE / 2)
                    assert(abs(red - (part * 31 + (31 - part) * 16) / 31) <= 1);
                else
                    assert(part == 31 ? pixels[y][x] == 0xffff || pixels[y][x] == RED
                                      : pixels[y][x] == RED);
                if (part * 255 / 31 > MOSTLY + 9 && y < COVER_SIDE / 2)
                    assert(*surface_depth(surface, x, y) == NEW_DEPTH);
            }
    }
    late = NULL;
    rounding = NONE;
    apple.tile = NULL;
}

static uint8_t listed_surface[0x100];
static uint16_t listed_pixels[TILE * TILE], listed_depths[TILE * TILE];

static void draw_listed(void)
{
    assert(collecting && !late_count);
    late_surface = listed_surface;
    late[late_count++] = (struct late){
        .x = 3, .y = 2, .part = MOSTLY, .color = 0xffff, .depth = NEW_DEPTH};
}

/* The list has memory only while the corners are round. The pixels kept while Cover
 * Flow draws its covers are blended right after. A full list takes no more. */
static void late_list_contracts(void)
{
    int before = allocations;
    cover_corners_set(CORNERS_ROUNDED);
    cover_corners_follow();
    assert(corners_hooked && !late && allocations == before);
    RV_FIELD(listed_surface, GameSurface_pixels, uint16_t *) = listed_pixels;
    RV_FIELD(listed_surface, GameSurface_depth, uint16_t *) = listed_depths;
    RV_FIELD(listed_surface, GameSurface_width, uint32_t) = TILE;
    memset(listed_depths, 0xff, sizeof listed_depths);
    during_next = draw_listed;
    next_result = 0x600d;
    assert(draw_list(1, NULL) == 0x600d && passed[0] == 1);
    during_next = NULL;
    assert(!collecting && !late_count && !late && allocations == before + 1);
    assert(listed_pixels[2 * TILE + 3] == mix565(0xffff, 0, MOSTLY));
    assert(*surface_depth(listed_surface, 3, 2) == NEW_DEPTH);

    static uint8_t tile[0x100];
    RV_FIELD(tile, GLTile_surface, uint8_t *) = listed_surface;
    RV_FIELD(tile, GLTile_color, uint16_t *) = listed_pixels;
    RV_FIELD(tile, GLTile_depth, uint16_t *) = listed_depths;
    apple.all = GLTile_TestDepth;
    for (int i = 0; i < 2; i++) {
        edge[i].pixel = &listed_pixels[i];
        edge[i].place = (uint8_t)i;
    }
    late = late_memory.block;
    collecting = 1;
    late_count = LATE - 1;
    edges = 2;
    assert(!keep_for_later(tile) && late_count == LATE - 1);
    edges = 1;
    assert(keep_for_later(tile) && late_count == LATE);
    assert(!keep_for_later(tile) && late_count == LATE);
    collecting = late_count = edges = 0;
    late = NULL;
    /* The memory goes once no frame came between two looks. */
    late_memory.timer = NULL;
    late_memory.used = 1;
    scratch_idle(&late_memory);
    assert(late_memory.block && !late_memory.used);
    late_memory.timer = NULL;
    scratch_idle(&late_memory);
    assert(!late_memory.block && allocations == before);
    draw_list(1, NULL);
    assert(allocations == before + 1);
    apple.all = NULL;

    cover_corners_set(CORNERS_SQUARE);
    cover_corners_follow();
    assert(!corners_hooked && !late && allocations == before);
    alloc_fails = 1; /* the corners are round all the same */
    cover_corners_set(CORNERS_ROUNDED);
    cover_corners_follow();
    assert(corners_hooked && !late);
    draw_list(1, NULL);
    assert(!collecting);
    cover_corners_set(CORNERS_SQUARE);
    cover_corners_follow();
    cover_corners_set(CORNERS_ROUNDED);
}

/* The start of the curve moves evenly while a cover turns. */
static void turning_cover_contracts(void)
{
    enum { S_STEP = 700, T_STEP = 512 };

    curve = WHOLE / COVER_SIDE * 17;
    for (int32_t t_end = 0; t_end <= WHOLE; t_end += WHOLE) {
        int32_t s_last = curve,
                t_last = t_end ? curve + T_STEP / 2 : curve - T_STEP / 2;
        for (turn = 0; turn <= TURNED; turn++) {
            int32_t s_start = start_across(S_STEP),
                    t_start = start_along(T_STEP, t_end);
            assert(s_start <= s_last);
            assert(s_last - s_start <= S_STEP / 2 / TURNED + 1);
            assert(t_start <= t_last);
            assert(t_last - t_start <= (t_end ? T_STEP / TURNED + 1 : 0));
            s_last = s_start;
            t_last = t_start;
            if (!turn)
                assert(s_last == curve);
        }
        assert(s_last == curve - S_STEP / 2 && t_last == curve - T_STEP / 2);
    }
}

static void front_cover_contracts(void)
{
    const int step = WHOLE / COVER_SIDE;
    turn = 0;
    /* In the firmware a cover that faces the viewer has the middle of a pixel in s
     * and a point 0.4 pixels lower in t. The reflection has twice the step and
     * starts on the cover's last row. */
    const struct pose cover = {step / 2, step * 9 / 10, step, 0, step};
    const struct pose reflection = {step / 2, 0, step, 0, 2 * step};
    for (int radius = 1; radius <= RVT_COVER_RADIUS_MAX; radius++)
        for (int spans = 0; spans < 2; spans++)
            for (rounding = ALL_FOUR; rounding <= TOP_TWO; rounding++) {
                set_theme_radius(radius);
                int from_corner = cover_corners_reach();
                form.circle = cover_corners_round();
                int height = rounding == ALL_FOUR ? COVER_SIDE - 1 : COVER_SIDE;
                curve = step * from_corner;
                draw_cover_tiles(rounding == ALL_FOUR ? &cover : &reflection, spans);
                for (int y = 0; y < COVER_SIDE; y++)
                    for (int x = 0; x < COVER_SIDE; x++) {
                        int covered = cover_pixels[y][x] >> 11, wanted = 31;
                        if (rounding == ALL_FOUR || y < COVER_SIDE / 2)
                            wanted = (int)eased_coverage(x, y, COVER_SIDE, height,
                                                         from_corner, form.circle) >>
                                     3;
                        assert(abs(covered - wanted) <= 7);
                        check_depth(x, y);
                        assert(cover_pixels[y][x] ==
                               cover_pixels[y][COVER_SIDE - 1 - x]);
                    }
                if (radius >= 4)
                    assert(!cover_pixels[0][0]);
            }
}

/* The shape corners_follow takes from main, without its hooks. */
static void take_shape(void)
{
    cover_reach = cover_corners_reach();
    cover_round = cover_corners_round();
}

/* A quad's functions are the firmware's again after it, and the page on the back
 * has half the curve. */
static void cover_quad_contracts(void)
{
    static uint8_t tile[0x100], renderer[0x200];
    int32_t points[12] = {0};
    take_shape();
    uint32_t texture = 5;
    int32_t whole = WHOLE / COVER_SIDE * cover_corners_reach();
    RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) = GLTile_TestDepth;
    RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) =
        GLTile_TestDepthSpans;
    RV_FIELD(tile, GLTile_draw_function, draw_fn *) = draw_white;
    rounding = NONE;
    begin_draw(tile, NULL); /* another quad */
    assert((RV_FIELD(tile, GLTile_draw_function, draw_fn *) == draw_white));
    rounding = ALL_FOUR;
    begin_draw(tile, NULL);
    assert((RV_FIELD(tile, GLTile_draw_function, draw_fn *) == draw_tile));
    RV_FIELD(renderer + ArtworkRenderer_cover_points, GLVertexArray_data,
             const int32_t *) = points;
    memcpy(renderer + ArtworkRenderer_cover_mesh + GLQuadMesh_texture, &texture, 4);
    next_result = 0x600d;
    assert(draw_quad(1, renderer, NULL, ALL_FOUR) == 0x600d && curve == whole);
    assert(turn == 0);
    points[2] = 2 << 16; /* the two sides 2 units apart in depth */
    draw_quad(1, renderer, NULL, ALL_FOUR);
    assert(turn == TURNED / 2);
    points[5] = 40 << 16;
    draw_quad(1, renderer, NULL, ALL_FOUR);
    assert(turn == TURNED);
    assert((RV_FIELD(tile, GLTile_draw_function, draw_fn *) == draw_white));
    assert((RV_FIELD(tile, GLTile_cover_tile_function, cover_all_fn *) ==
            GLTile_TestDepth));
    assert((RV_FIELD(tile, GLTile_cover_spans_function, cover_spans_fn *) ==
            GLTile_TestDepthSpans));
    assert(rounding == NONE && !apple.tile);
    memcpy(renderer + ArtworkRenderer_back_texture, &texture, 4);
    draw_quad(1, renderer, NULL, TOP_TWO);
    assert(curve == whole / 2);
    set_theme_radius(RVT_COVER_RADIUS_MAX); /* the page has a limit of its own */
    take_shape();
    draw_quad(1, renderer, NULL, TOP_TWO);
    assert(curve == WHOLE / COVER_SIDE * PAGE_REACH / 2 && !form.circle);
    style_reset();
    cover_corners_set(CORNERS_ROUNDED);
    take_shape();
    texture = 6; /* the page exists, the front is showing */
    memcpy(renderer + ArtworkRenderer_back_texture, &texture, 4);
    draw_quad(1, renderer, NULL, TOP_TWO);
    assert(curve == whole);
}

static void page_header_contracts(void)
{
    enum { WIDTH = 80, HEIGHT = 40, LEFT = 6, TOP = 5, OUTER = 64 };

    static uint8_t page[HEIGHT][WIDTH][4], before[HEIGHT][WIDTH][4];
    static const uint8_t background[] = {220, 240, 250, 255}; /* blue first */
    static const uint8_t roles[RVT_ROLES][3] = {
        [RVT_ROLE_BACKGROUND] = {250, 240, 220},
    };
    uint8_t prefix[RVT_STYLE_BYTES];
    prefix_custom(prefix, roles, 0, 0, NULL);
    style_set(prefix, 1);
    assert(render_bind(1));
    /* On the screen, a redraw of a part of it, and on the page's own picture. */
    for (int part = 0; part < 3; part++) {
        int top = part == 2 ? 0 : TOP;
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++) {
                int line = x == LEFT || x == LEFT + OUTER - 1 || y == top;
                memset(page[y][x], line ? 0x80 : 0x20, 4);
            }
        memcpy(before, page, sizeof page);
        struct header at = {
            &page[0][0][0], WIDTH * 4,
            LEFT,           top,
            OUTER,          {top + 1, LEFT + 1, HEIGHT, LEFT + OUTER - 1}};
        if (part == 1) { /* a redraw of rows 10 on and columns up to 40 */
            at.clip[0] = 10;
            at.clip[3] = 40;
        }
        round_header(&at, 0, OUTER);
        for (int y = 0; y < HEIGHT; y++)
            for (int x = 0; x < WIDTH; x++) {
                int column = x - LEFT, row = y - top;
                int corner = row >= 0 && row < 17 && column >= 0 && column < OUTER &&
                             (column < 17 || column >= OUTER - 17);
                if (part == 1)
                    corner = corner && y >= 10 && x < 40;
                if (!corner)
                    assert(!memcmp(page[y][x], before[y][x], 4));
                else if (!eased_coverage(column, row, OUTER, OUTER, 17, 0))
                    assert(part == 2 ? !memcmp(page[y][x], background, 4)
                                     : !page[y][x][3]);
                else if (eased_coverage(column, row, OUTER, OUTER, 17, 0) < 255) {
                    /* The line, as clear as the curve leaves it. */
                    int covered = eased_coverage(column, row, OUTER, OUTER, 17, 0);
                    assert(page[y][x][3] == (part == 2 ? 255 : covered));
                    for (int i = 0; i < 3; i++) {
                        int share = part == 2 ? covered : 255;
                        int behind = background[i] * (255 - share);
                        assert(page[y][x][i] >= (0x20 * share + behind) / 255);
                        assert(page[y][x][i] <= (0x80 * share + behind) / 255);
                    }
                } else if (eased_coverage(column, row, OUTER, OUTER, 17, 0) == 255 &&
                           (!column || !row || column == OUTER - 1 ||
                            !eased_coverage(column - 1, row - 1, OUTER - 2, OUTER - 2,
                                            16, 0)))
                    assert(page[y][x][0] == 0x80); /* the line */
                else if (column && row && column < OUTER - 1 &&
                         eased_coverage(column - 1, row - 1, OUTER - 2, OUTER - 2, 16,
                                        0) == 255)
                    assert(page[y][x][0] == 0x20);
            }
    }
    render_bind(0);
    style_reset();
}

/* The curve given to other extensions is the one drawn, for every radius of a theme. */
static void curve_service_contracts(void)
{
    static uint8_t renderer[0x200];
    int32_t points[12] = {0};
    uint32_t texture = 5;
    const struct cover_curve_service *service = (const void *)&main_table;
    assert(service->id == COVER_CURVE_ID);
    RV_FIELD(renderer + ArtworkRenderer_cover_points, GLVertexArray_data,
             const int32_t *) = points;
    memcpy(renderer + ArtworkRenderer_cover_mesh + GLQuadMesh_texture, &texture, 4);
    corners_hooked = 1;
    for (int radius = 1; radius <= RVT_COVER_RADIUS_MAX; radius++)
        for (int back = 0; back < 2; back++) {
            set_theme_radius(radius);
            uint32_t page = back ? texture : 0;
            memcpy(renderer + ArtworkRenderer_back_texture, &page, 4);
            draw_quad(1, renderer, NULL, ALL_FOUR);
            const uint16_t *drops = service->drops();
            assert(drops[0] == curve && !drops[COVER_CURVE_POINTS - 1]);
            for (int i = 0; i < COVER_CURVE_POINTS; i++) {
                double side = curve; /* all products are whole and below 2^53 */
                double x = curve - i * (WHOLE / COVER_CURVE_SIDE), y = curve - drops[i];
                assert(!i || drops[i] <= drops[i - 1]);
                if (x <= 0) {
                    assert(!drops[i]);
                    continue;
                }
                for (int past = 0; past < 2; past++, y++) {
                    double eased = side * side * side - x * x * x - y * y * y;
                    double round = side * (side * side - x * x - y * y);
                    int inside =
                        eased * (ROUND_STEPS - form.circle) + round * form.circle >= 0;
                    assert(past ? !inside || y > side : inside);
                }
            }
        }
    corners_hooked = 0;
    assert(!service->drops());
    style_reset();
    cover_corners_set(CORNERS_ROUNDED);
}

static void corner_hook_contracts(void)
{
    int before = binds;
    bind_failures_at = before + 3;
    cover_corners_follow();
    assert(binds == before && !corners_hooked);
    bind_failures_at = 0;
    cover_corners_follow();
    cover_corners_follow();
    assert(binds == before + (int)RV_COUNT(corner_hooks));
    cover_corners_set(CORNERS_SQUARE);
    cover_corners_follow();
    assert(binds == before);
    cover_corners_set(CORNERS_ROUNDED);
}

/* The row over the theme, and the blended corners of the flat cover. */
static void cover_corners_contracts(void)
{
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    prefix_custom(prefix, roles, 0, 0, NULL);
    prefix[RVT_STYLE_COVER_RADIUS] = 10;
    style_reset();
    cover_corners_set(CORNERS_THEME);
    assert(cover_corners_radius() == 0);
    style_set(prefix, 1);
    assert(cover_corners_radius() == 10); /* without the flat flag */
    cover_corners_set(CORNERS_SQUARE);
    assert(cover_corners_radius() == 0);
    cover_corners_set(CORNERS_ROUNDED);
    assert(cover_corners_radius() == 12 && cover_corners_reach() == 17);
    style_reset();
    assert(cover_corners_radius() == 12);
    front_cover_contracts();
    turned_cover_contracts();
    hidden_cover_contracts();
    late_blend_contracts();
    turning_cover_contracts();
    set_theme_radius(44);
    assert(cover_corners_reach() == 62 && cover_corners_round() == 0);
    set_theme_radius(RVT_COVER_RADIUS_MAX);
    assert(cover_corners_reach() == 64 && cover_corners_round() == ROUND_STEPS);
    style_reset();
    cover_corners_set(CORNERS_ROUNDED);
    cover_quad_contracts();
    page_header_contracts();
    curve_service_contracts();
    corner_hook_contracts();
    late_list_contracts();
    cover_corners_set(CORNERS_THEME);

    uint16_t from[COVER_SIDE], to[COVER_SIDE];
    memset(from, 0xff, sizeof from);
    for (int row = 0; row < COVER_SIDE; row++) {
        memset(to, 0, sizeof to);
        copy_row(to, from, row, 17);
        for (int i = 0; i < COVER_SIDE; i++) {
            unsigned covered = eased_coverage(i, row, COVER_SIDE, COVER_SIDE, 17, 0);
            assert(to[i] == mix565(0xffff, 0, covered));
        }
        memset(to, 0, sizeof to);
        copy_row(to, from, row, 0);
        assert(!memcmp(to, from, sizeof to));
    }
    assert(mix565(0xffff, 0, 255) == 0xffff && mix565(0xffff, 0, 0) == 0 &&
           mix565(0x1234, 0x1234, 77) == 0x1234);
}

/* The latch: the first action binds the watch and holds presses off until
 * the message loop runs dry after the switch, which also ends the watch; a
 * watch still bound goes at unload; without memory for the watch the switch
 * runs unlatched. */
static void latch_contracts(void)
{
    int before = binds;
    assert(latch_begin() && binds == before + 1 && !latch_begin());
    next_result = 0;
    assert(process_message(1, 0, NULL) == 0 && binds == before + 1 &&
           latched); /* still loading */
    latch_finish();
    next_result = 0x600d;
    assert(process_message(1, 0, NULL) == 0x600d && latched); /* a message handled */
    next_result = 0;
    assert(process_message(1, 0, NULL) == 0 && !latched && binds == before);
    assert(latch_begin() && latched && binds == before + 1);
    latch_finish();
    latch_unload();
    assert(binds == before && !latched);
    bind_failures_at = binds + 1;
    assert(latch_begin() && binds == before && !latched);
    bind_failures_at = 0;
    latch_finish();
    latch_unload();
    next_result = 0x600d;
}

/* The Theme list: Classic, the folder's themes in order, the active theme
 * kept in order when the list is full, and a last row for the overflow or
 * the trouble. */
static void picker_contracts(void)
{
    static char many_names[70][16];
    static const char *many[70];
    const char *detail = (const char *)1;
    for (unsigned i = 0; i < 70; i++) {
        snprintf(many_names[i], sizeof many_names[i], "t%02u.rvt", i);
        many[i] = many_names[i];
    }
    folder = many;
    folder_count = 70;
    unreadable = NULL;
    provided = NULL;
    memset(&look_state.active, 0, sizeof look_state.active);
    strcpy(look_state.active.id, "t99");
    strcpy(look_state.active.name, "Last");
    assert(theme_picker_rows(NULL) == 1 + 64 + 1 && allocations == 1 && count == 64);
    assert(!strcmp(theme_picker_row(NULL, 0, &detail), "Classic") && !detail);
    assert(!strcmp(theme_picker_row(NULL, 1, &detail), "Named") &&
           !strcmp(entries[0].id, "t00"));
    assert(!strcmp(entries[62].id, "t62") && !strcmp(entries[63].id, "t99"));
    assert(!strcmp(theme_picker_row(NULL, 64, &detail), "Last"));
    assert(!strcmp(theme_picker_row(NULL, 65, &detail), "64 shown, more on the iPod"));
    assert(theme_picker_initial(NULL) == 64 && !theme_picker_select(NULL, 65) &&
           !module_loaded);
    theme_picker_released(NULL);
    assert(!allocations && !count && !overflow && !scanned);
    /* Sorting inside the list: inserted in place, the last entry dropped. */
    strcpy(look_state.active.id, "t005");
    assert(theme_picker_rows(NULL) == 66 && !strcmp(entries[1].id, "t005") &&
           !strcmp(entries[2].id, "t01"));
    assert(!strcmp(entries[63].id, "t62") && theme_picker_initial(NULL) == 2);
    theme_picker_released(NULL);
    /* Listed already: nothing moves. */
    strcpy(look_state.active.id, "t10");
    assert(theme_picker_rows(NULL) == 66 && !strcmp(entries[10].id, "t10") &&
           !strcmp(entries[63].id, "t63"));
    assert(theme_picker_initial(NULL) == 11);
    theme_picker_released(NULL);
    /* Room for every theme: the active one is among them or it is Classic's turn. */
    folder_count = 5;
    strcpy(look_state.active.id, "zzz");
    assert(theme_picker_rows(NULL) == 6 && theme_picker_initial(NULL) == 0);
    theme_picker_released(NULL);
    strcpy(look_state.active.id, "t03");
    assert(theme_picker_rows(NULL) == 6 && theme_picker_initial(NULL) == 4);
    theme_picker_released(NULL);
    /* An empty folder lists Classic alone; no memory for the list says so. */
    folder_count = 0;
    assert(theme_picker_rows(NULL) == 1 && !allocations);
    theme_picker_released(NULL);
    folder_count = 5;
    alloc_fails = 1;
    assert(theme_picker_rows(NULL) == 2 &&
           !strcmp(theme_picker_row(NULL, 1, &detail), "Not enough memory"));
    theme_picker_released(NULL);
    assert(!allocations);
    loaded &= ~(1u << THEMED_MODULE);
    load_failures = 1u << THEMED_MODULE;
    assert(theme_picker_rows(NULL) == 2 &&
           !strcmp(theme_picker_row(NULL, 1, &detail), "Restart the iPod"));
    load_failures = 0;
    loaded |= 1u << THEMED_MODULE;
    theme_picker_released(NULL);
    folder_count = 0;
    memset(&look_state.active, 0, sizeof look_state.active);
}

/* The draw hooks bind while a look is on. The engraved label hook binds
 * only over a dark background. A bind that fails leaves none bound. */
static void bind_contracts(void)
{
    assert(render_bind(1) && binds == (int)THEMED_HOOKS);
    assert(render_bind(1) && binds == (int)THEMED_HOOKS);
    assert(render_bind(0) && binds == 0);
    legacy_sites_only = 1;
    assert(bind_reflection(1) && reflection_bound == &legacy_blend && binds == 1);
    assert(reflection_blend(0xabcd, 0xffff, 0x8000, NULL) == 0x600d);
    assert(passed[0] == 0xabcd && passed[1] == reflection_word.word &&
           passed[2] == 0x8000);
    assert(bind_reflection(0) && !binds);
    set_dark(1);
    display_bg_written = 0xffffffffu;
    assert(bind_display_background(1) && !display_bg_bound && !binds &&
           display_bg_written == 0xffffffffu);
    set_dark(0);
    legacy_sites_only = 0;
    bind_failures_at = 5;
    assert(!render_bind(1) && binds == 0);
    bind_failures_at = 0;
    assert(render_bind(0) && binds == 0);
    set_dark(1);
    assert(render_bind(1) && binds == (int)THEMED_HOOKS + 3);
    assert(display_bg_bound && display_bg_written == 0xff181818u);
    assert(display_background(0x1234, 0xffffffffu, NULL) == 0x600d &&
           passed[0] == 0x1234 && passed[1] == 0xff181818u);
    assert(display_background(0x1234, 0x00ffffffu, NULL) == 0x600d &&
           passed[0] == 0x1234 && passed[1] == 0x00181818u);
    assert(display_background(0x1234, 0x00000000u, NULL) == 0x600d &&
           passed[0] == 0x1234 && passed[1] == 0x00000000u);
    assert(display_background(0x1234, 0xffffffffu, NULL) == 0x600d &&
           passed[0] == 0x1234 && passed[1] == 0xff181818u);
    assert(render_bind(1) && binds == (int)THEMED_HOOKS + 3);
    bind_failures_at = THEMED_HOOKS + 3;
    assert(render_bind(0) && binds == 0 && !display_bg_bound &&
           display_bg_written == 0xffffffffu);
    assert(!render_bind(1) && binds == 0 && !display_bg_bound &&
           display_bg_written == 0xffffffffu);
    bind_failures_at = 0;
    assert(render_bind(1) && binds == (int)THEMED_HOOKS + 3 &&
           display_bg_written == 0xff181818u);
    set_dark(0);
    assert(render_bind(1) && binds == (int)THEMED_HOOKS && !display_bg_bound &&
           display_bg_written == 0xffffffffu);
    assert(render_bind(0) && binds == 0);
}

/* The whole of a switch from main's side: a saved theme whose file is gone
 * falls back to Classic in the saved appearance, the settings keep the
 * appearance and drop the id, the draw hooks and the latch bind, and unload
 * puts everything back. */
static void look_contracts(void)
{
    char id[RVT_ID_BYTES] = "example";
    memset(&look_state, 0, sizeof look_state);
    style_reset();
    set_dark(0);
    style_set_accent(ACCENT_DEFAULT);
    strcpy(theme_id_setting, "example");
    rv_setting_int_set(NULL, KEY_DARK, DARK_ON);
    setting_ints[KEY_ACCENT] = ACCENT_DEFAULT;
    setting_ints[KEY_AVAILABLE] = 1;
    folder_count = 0;
    unreadable = "example";
    redraws = 0;
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!look_state.active.id[0] && look_state.active.dark && style_dark() &&
           !style_from_theme());
    assert(setting_ints[KEY_DARK] == DARK_ON && !strcmp(theme_id_setting, "example") &&
           setting_ints[KEY_AVAILABLE] == 1);
    assert(!strcmp(look_problem(PANE_THEME), "Theme unavailable") &&
           !look_problem(PANE_DARK));
    /* The draw hooks, reflection, display background, the engraved label hook and the
     * latch. */
    assert(look_dark_available() && binds == (int)THEMED_HOOKS + 4);
    assert(canvas_colors && redraws == 1 && !module_loaded && !open_files &&
           !look_theming_off());
    /* The canvases take Classic dark's roles, the derived ones included. */
    assert(canvas_colors[RV_COLOR_ROLE_DIM] == 0xff8f8f8f &&
           canvas_colors[RV_COLOR_ROLE_PARAGRAPH] == 0xffaeaeae &&
           canvas_colors[RV_COLOR_ROLE_FILL] == 0xff2f2f2f &&
           canvas_colors[RV_COLOR_ROLE_SEPARATOR] == 0xff3e3e3e &&
           canvas_colors[RV_COLOR_ROLE_ACCENT_WASH] == 0xff123a52);
    /* A second press while the latch holds changes nothing. */
    look_switch(id, 0, ACCENT_DEFAULT, PANE_DARK);
    assert(look_state.active.dark && setting_ints[KEY_DARK] == DARK_ON && redraws == 1);
    /* An accent change keeps the stored theme too; choosing Classic drops it. */
    latch_unload();
    look_accent(ACCENT_FIRST);
    assert(!strcmp(theme_id_setting, "example") && style_accent() == ACCENT_FIRST);
    latch_unload();
    look_switch("", 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!theme_id_setting[0] && !look_problem(PANE_THEME));
    latch_unload();
    look_unload();
    assert(bank_is_stock() && binds == 0 && !canvas_colors && !look_state.active.dark);
    /* Classic light shows without a pack; the first accent loads Classic's,
     * so the derived roles follow the accent too. */
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    assert(!style_loaded());
    look_accent(ACCENT_FIRST + 6);
    assert(style_loaded() && !style_from_theme() &&
           style_accent() == ACCENT_FIRST + 6 && !look_problem(PANE_ACCENT));
    assert(canvas_colors && canvas_colors[RV_COLOR_ROLE_ACCENT_TEXT] == 0xffc41e56 &&
           canvas_colors[RV_COLOR_ROLE_ACCENT_WASH] == 0xfff6dce4);
    latch_unload();
    look_unload();

    /* A theme with one appearance is shown in it whatever Dark Mode asked:
     * the row's value and the stored setting say which, the pane says what
     * the theme lacks, and a refused toggle leaves them so. */
    struct built light_only, dark_only;
    build_light_only(&light_only, PROVIDED_ID, "Day");
    build_file_at(&dark_only, PROVIDED_ID, "Night", NULL, 0, NULL, 0, NULL, NULL);
    provided = &light_only;
    unreadable = NULL;
    memset(id, 0, sizeof id); /* ids are zero-padded */
    strcpy(id, PROVIDED_ID);
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!strcmp(look_state.active.id, PROVIDED_ID) && !look_state.active.dark &&
           !style_dark());
    assert(setting_ints[KEY_DARK] == DARK_OFF && !look_dark_available() &&
           !look_problem(PANE_DARK) && !look_problem(PANE_THEME) &&
           !strcmp(look_appearance_note(), "Theme only supports light mode"));
    latch_unload();
    rv_setting_int_set(NULL, KEY_DARK,
                       DARK_ON); /* the press, as the store sees it first */
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    assert(!look_state.active.dark && setting_ints[KEY_DARK] == DARK_OFF &&
           !look_problem(PANE_DARK) &&
           !strcmp(look_appearance_note(), "Theme only supports light mode") &&
           !open_files);
    latch_unload();
    provided = &dark_only;
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    assert(look_state.active.dark && style_dark() &&
           setting_ints[KEY_DARK] == DARK_ON &&
           !strcmp(look_appearance_note(), "Theme only supports dark mode"));
    latch_unload();
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    look_switch(id, 0, ACCENT_DEFAULT, PANE_DARK);
    assert(look_state.active.dark && setting_ints[KEY_DARK] == DARK_ON &&
           !look_problem(PANE_DARK) &&
           !strcmp(look_appearance_note(), "Theme only supports dark mode"));
    latch_unload();
    look_switch("", 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!look_appearance_note() && look_dark_available());
    latch_unload();
    look_unload();
    provided = NULL;

    /* A theme with bitmaps for extensions, or one asking for flat icons,
     * holds the core's asset provider; Classic and unload release it and free
     * the index; the end of disk mode keeps both until another file turns up
     * under the id; a provider another extension holds is said under Theme. */
    struct built with, flat, swapped;
    const struct asset_payload one = {
        OWNER_A, 5, RVT_EXTENSION_BITMAP, sizeof menu_a, MENU_BMAP_BYTES, menu_a, 0};
    with_assets(&one, 1, &with);
    provided = &with;
    unreadable = NULL;
    strcpy(id, PROVIDED_ID);
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!strcmp(look_state.active.id, PROVIDED_ID) && core_provider == &provider &&
           live_count == 1);
    assert(look_state.active.header_crc == le32(with.bytes + RVT_HEADER_CRC) &&
           !look_problem(PANE_THEME));
    latch_unload(); /* the message queue empties between presses */
    look_accent(ACCENT_FIRST);
    assert(core_provider == &provider && live_count == 1);
    latch_unload();
    look_switch("", 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!core_provider && !live_count && !allocations);
    latch_unload();
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(core_provider == &provider);
    latch_unload();
    look_volume_changed();
    assert(core_provider == &provider && live_count == 1 && !look_state.stock_checked);
    build_file_at(&swapped, PROVIDED_ID, "Other", NULL, 0, NULL, 0, NULL, NULL);
    provided = &swapped;
    look_volume_changed();
    assert(!core_provider && !live_count && !allocations && !open_files);
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    prefix_custom(prefix, roles, RVT_FLAG_FLAT_ICONS, 0, NULL);
    build_file_at(&flat, PROVIDED_ID, "Flat", NULL, 0, NULL, 0, NULL, prefix);
    provided = &flat;
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(core_provider == &provider && !live_count);
    latch_unload();
    provided = &swapped; /* flat icons stay bound without an index */
    look_volume_changed();
    assert(core_provider == &provider && !live_count);
    provided = &flat;
    look_switch("", 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!core_provider);
    latch_unload();
    provider_held = 1;
    provided = &with;
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    assert(!strcmp(look_problem(PANE_THEME), "Artwork held by another extension") &&
           live_count == 1);
    assert(!core_provider);
    provider_held = 0;
    look_unload();
    assert(!core_provider && !live_count && !allocations && bank_is_stock());
    provided = NULL;
}

/* The message loop runs dry: presses count again. */
static void presses_done(void)
{
    uint32_t result = next_result;
    next_result = 0;
    assert(process_message(1, 0, NULL) == 0 && !latched);
    next_result = result;
}

/* Whether `source` has the font asset `name`, placed whole in its file. */
static int bundled(const char *source, uint32_t font, const char *name, uint32_t bytes)
{
    struct rv_file *file = NULL;
    struct section place = {1, 0, 0};
    font_name = name;
    if (!theme_font(source, font, &file, &place)) {
        assert(!open_files);
        return 0;
    }
    assert(file == &classic_file && open_files == 1);
    rv_file_close(self, file);
    return !place.offset && place.bytes == bytes && place.crc == crc(font_bytes, 44);
}

/* A bundled source opens its asset, sized by the font's table directory; so
 * does a theme that names the font. An unknown name is no font. */
static void bundled_contracts(void)
{
    /* Two tables, the one listed first ending last: 60 bytes. */
    static const uint8_t directory[44] = {0, 1,         0,        0,         0,
                                          2, [23] = 52, [27] = 8, [39] = 44, [43] = 8};
    memcpy(font_bytes, directory, sizeof directory);
    font_size = sizeof font_bytes;
    assert(bundled("@inter", 0, "font-inter", 60));
    assert(bundled("@atkinson", 1, "font-atkinson-bold", 60));
    assert(!bundled("@inter", 0, "font-nunito", 60));
    /* Bold text without a bold asset takes the regular one. */
    assert(bundled("@varelaround", 1, "font-varelaround", 60));
    assert(!bundled("@inter", 0, "font-inter-bold", 60));
    assert(!bundled("", 0, "font-inter", 60));

    static struct built b;
    static const char id[RVT_ID_BYTES] = PROVIDED_ID;
    struct look look;
    struct section pack;
    build_theme(&b, PROVIDED_ID, "Named");
    provided = &b;
    assert(theme_header(b.bytes, id, 1, &look, &pack) == THEME_OK && !look.fonts);
    assert(!bundled(id, 0, "font-gelasio", 60));
    memcpy(b.bytes + RVT_HEADER_FONT_FAMILY, "gelasio", 7);
    sign_header(&b);
    assert(theme_header(b.bytes, id, 1, &look, &pack) == THEME_OK && look.fonts == 3);
    assert(bundled(id, 0, "font-gelasio", 60));
    assert(bundled(id, 1, "font-gelasio-bold", 60));
    memcpy(b.bytes + RVT_HEADER_FONT_FAMILY, "unknown", 7);
    sign_header(&b);
    assert(theme_header(b.bytes, id, 1, &look, &pack) == THEME_OK && !look.fonts);
    assert(!bundled(id, 0, "font-unknown", 60));
    memset(b.bytes + RVT_HEADER_FONT_FAMILY, 'a', RVT_FONT_FAMILY_BYTES);
    sign_header(&b);
    assert(!bundled(id, 0, "font-inter", 60));
    provided = NULL;

    /* A directory past the read, a short file and a font above the limit. */
    font_bytes[4] = 1;
    assert(!bundled("@inter", 0, "font-inter", 60));
    font_bytes[4] = 0;
    font_size = 12;
    assert(!bundled("@inter", 0, "font-inter", 60));
    font_size = sizeof font_bytes;
    font_bytes[24] = 1;
    assert(!bundled("@inter", 0, "font-inter", 60));
    font_size = 0;
}

/* A font change waits for a running glyph pass and runs once the pass has
 * ended; presses queued behind a switch end in one more switch; without memory
 * the fonts stay and the Font pane alone says so; unload
 * brings Helvetica back, or closes Apple's faces without memory for the module. */
static void font_contracts(void)
{
    int before = timers;
    font_switches = 0;
    problem = 0;
    look_font();
    assert(!font_switches && timers == before);
    font_wanted = "example";
    font_settled = 0;
    look_font();
    look_font();
    assert(!font_switches && timers == before + 1 && !module_loaded);
    font_settled = 1;
    font_memory = 0;
    font_retry(NULL);
    assert(font_switches == 1 && !font_drawn[0] && !module_loaded &&
           !strcmp(look_problem(PANE_FONT), "Not enough memory") &&
           !look_problem(PANE_THEME));
    presses_done();
    font_memory = 1;
    look_font();
    assert(font_switches == 2 && !strcmp(font_drawn, "example") &&
           !look_problem(PANE_FONT));
    /* Two more presses before the loop ran dry: one timer, then the last. */
    font_wanted = "third";
    look_font();
    font_wanted = "example";
    look_font();
    assert(font_switches == 2 && latched);
    font_wanted = "third";
    look_font();
    assert(font_switches == 2 && timers == before + 2);
    presses_done();
    font_retry(NULL);
    assert(font_switches == 3 && !strcmp(font_drawn, "third"));
    presses_done();
    font_wanted = "example";
    look_font();
    presses_done();
    font_switches = 2;
    /* A file on another font than its letters: Helvetica rebuilds them too. */
    font_refused = 1;
    font_wanted = "";
    look_font();
    assert(font_switches == 3 && !font_refused && !font_drawn[0]);
    presses_done();
    font_wanted = "example";
    look_font();
    presses_done();
    /* A theme's problem and the font's stay on their own panes. */
    problem = RV_TEXT(problem, apply_theme);
    problem_at = PANE_THEME;
    font_wanted = "";
    font_memory = 0;
    look_font();
    assert(look_problem(PANE_THEME) && look_problem(PANE_FONT));
    presses_done();
    problem = 0;
    font_memory = 1;
    look_unload();
    assert(font_switches == 6 && !font_drawn[0] && !font_closed);
    font_drawn = "example";
    module_load_fails = 1;
    look_unload();
    assert(font_switches == 6 && !font_drawn[0] && font_closed == 1);
    module_load_fails = 0;
    timers = before;
}

/* A switch waits for its header read with the latch closed and the screen
 * unchanged, and finishes in the callback; a failed read reads again on the
 * UI task; unload closes the file and drops the read. */
static void waiting_contracts(void)
{
    char id[RVT_ID_BYTES] = "example";
    memset(&look_state, 0, sizeof look_state);
    style_reset();
    set_dark(0);
    style_set_accent(ACCENT_DEFAULT);
    strcpy(theme_id_setting, "");
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    setting_ints[KEY_ACCENT] = ACCENT_DEFAULT;
    setting_ints[KEY_AVAILABLE] = 1;
    unreadable = NULL;
    provided = NULL;
    redraws = 0;
    work_waits = 1;
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    assert(work_waiting.work && open_files == 1 && latch_held() && !waiting->file);
    assert(!look_state.active.id[0] && !redraws && !module_loaded);
    /* A press meanwhile changes nothing. */
    look_switch("", 1, ACCENT_DEFAULT, PANE_DARK);
    assert(work_waiting.work && !look_state.active.dark &&
           setting_ints[KEY_DARK] == DARK_OFF);
    look_delivers(RV_OK);
    assert(!strcmp(look_state.active.id, "example") &&
           !strcmp(theme_id_setting, "example"));
    assert(redraws == 1 && !open_files && !allocations && !look_problem(PANE_THEME));
    latch_unload();
    /* Menu Layout and Menu Covers follow once the switch is done. */
    menu_layout_set(LAYOUT_FULL);
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    look_follow(FOLLOW_LOOK);
    look_follow(FOLLOW_SCHEDULE);
    assert(!hooked && waiting->cause == FOLLOW_LOOK);
    look_delivers(RV_OK);
    assert(hooked);
    menu_layout_set(LAYOUT_THEME);
    look_follow(FOLLOW_LOOK);
    assert(!hooked);
    latch_unload();
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    latch_unload();
    /* Classic dark reads its asset's header the same way. */
    look_switch("", 1, ACCENT_DEFAULT, PANE_DARK);
    assert(work_waiting.work && waiting->file == &classic_file &&
           look_state.active.id[0]);
    look_delivers(RV_OK);
    assert(!look_state.active.id[0] && look_state.active.dark && !open_files &&
           !look_problem(PANE_DARK));
    latch_unload();
    /* A failed read: the switch reads the file again here. */
    look_switch(id, 1, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_NOT_FOUND);
    assert(!strcmp(look_state.active.id, "example") && look_state.active.dark &&
           !open_files && !allocations);
    latch_unload();
    /* Dark Mode back to Off and an accent while Dark Mode On waits: the
     * settings follow the dark look once it is on the screen. */
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    look_switch(id, 0, ACCENT_DEFAULT, PANE_DARK);
    look_delivers(RV_OK);
    latch_unload();
    rv_setting_int_set(NULL, KEY_DARK, DARK_ON);
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    look_switch(id, 0, ACCENT_DEFAULT, PANE_DARK);
    setting_ints[KEY_ACCENT] = ACCENT_FIRST;
    look_accent(ACCENT_FIRST);
    assert(setting_ints[KEY_DARK] == DARK_OFF &&
           setting_ints[KEY_ACCENT] == ACCENT_FIRST);
    look_delivers(RV_OK);
    assert(look_state.active.dark && setting_ints[KEY_DARK] == DARK_ON &&
           setting_ints[KEY_ACCENT] == ACCENT_DEFAULT && !open_files && !allocations);
    latch_unload();
    /* Unload while the read waits. */
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    assert(work_waiting.work && open_files == 1);
    look_unload();
    assert(!work_waiting.work && !open_files && !allocations && bank_is_stock() &&
           !binds);
    /* At load the switch reads here. */
    look_switch_at_load(id, 0, ACCENT_DEFAULT);
    assert(!work_waiting.work && !strcmp(look_state.active.id, "example") &&
           !open_files);
    latch_unload();
    look_unload();
    work_waits = 0;
}

static int logged;

uint32_t rv_log_write(rv_extension_handle s, uint32_t level, const char *format, ...)
{
    (void)s, (void)level, (void)format;
    logged++;
    return 0;
}

static void reset_choices(void)
{
    memset(&look_state, 0, sizeof look_state);
    style_reset();
    set_dark(0);
    style_set_accent(ACCENT_DEFAULT);
    memset(theme_id_setting, 0, sizeof theme_id_setting);
    memset(setting_ints, 0, sizeof setting_ints);
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    setting_ints[KEY_AVAILABLE] = 1;
    blob_count = 0;
    unreadable = NULL;
    provided = NULL;
    problem = 0;
    standing_in = 0;
}

/* What the page's bar shows; -1 with the second line in its place. */
static int bar_shown(void)
{
    uint32_t value = 0, maximum = 0;
    page_bar(NULL, &value, &maximum);
    assert(!maximum || (maximum == 100 && value <= 100));
    return maximum ? (int)value : -1;
}

/* The change behind the page, from its wake read to the end, with the page open. */
static void change_runs(void)
{
    posts_run();
    assert(page_shown == 1 && page_is_open() && latch_held() && font_change_runs());
    if (work_waiting.work)
        look_delivers(RV_OK);
    while (hold_waiting)
        hold_next();
    timer_fires(slid);
    while (font_change_runs())
        assert(timer_fires(steps));
}

static void nothing_left(int before)
{
    assert(!page_shown && !page_is_open() && !font_change_runs() && !open_files &&
           !allocations && !work_waiting.work && !hold_waiting && timers == before &&
           !module_loaded);
}

/* A chosen font changes behind the page: the disk wakes first, both files are read, the
 * page has slid in, then the steps run a slice at a time. Theme, Dark Mode and Accent
 * show the page only while the disk keeps them waiting. */
static void page_contracts(void)
{
    char id[RVT_ID_BYTES] = "example";
    int before;
    reset_choices();
    memset(timer_slots, 0, sizeof timer_slots);
    before = timers;
    font_by_setting = 0;
    font_drawn = "";
    font_wanted = "new";
    font_settled = font_memory = 1;
    font_refused = font_switches = 0;
    page_pushes = holds = releases = 0;
    assert(part(FONTS_MODULE, 1));
    work_waits = holds_wait = 1;
    slice_clock = 1;

    look_font_chosen();
    /* Not from the setting's callback: its screen closes first. */
    assert(!page_shown && work_waiting.work && !holds && latch_held());
    posts_run();
    assert(page_shown == 1 && !strcmp(page_message(NULL), "Applying Font Change…"));
    assert(!bar_shown());
    /* Presses meanwhile start nothing. */
    look_font_chosen();
    look_font();
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    assert(!look_state.active.dark && !font_switches);
    look_follow(FOLLOW_LOOK);
    look_delivers(RV_OK);
    assert(holds == 1 && !font_step_at);
    hold_next();
    hold_next();
    assert(!font_switches && !font_step_at);
    assert(bar_shown() == FILES_PERCENT);
    assert(timer_fires(slid) && font_step_at == 1);
    int bar = bar_shown();
    assert(bar > FILES_PERCENT);
    /* A glyph pass or disk mode holds the next step. */
    font_settled = 0;
    assert(timer_fires(steps) && font_step_at == 1 && font_change_runs());
    font_settled = 1;
    /* The disk is read again so that it stays awake. */
    assert(timer_fires(disk_keep) && work_waiting.work);
    look_delivers(RV_OK);
    /* Not once a computer has asked for it. */
    host_app[App_disk_mode_state] = DiskModeState_Requested;
    assert(timer_fires(disk_keep) && !work_waiting.work && !open_files);
    host_app[App_disk_mode_state] = DiskModeState_Idle;
    while (font_change_runs()) {
        assert(timer_fires(steps) && bar_shown() >= bar);
        bar = bar_shown();
    }
    /* It stays while the page slides out. */
    assert(bar > FILES_PERCENT);
    page_progress(1);
    assert(bar_shown() == bar);
    assert(font_switches == 1 && !strcmp(font_drawn, "new") && releases == 1 &&
           !look_problem(PANE_FONT));
    nothing_left(before);
    presses_done();

    /* Without memory for the glyphs: the pane says so, the page closes. */
    font_wanted = "third";
    font_memory = 0;
    holds = 0;
    look_font_chosen();
    change_runs();
    assert(!strcmp(font_drawn, "new") && look_problem(PANE_FONT));
    nothing_left(before);
    presses_done();
    /* Nor for the module. */
    font_memory = 1;
    module_load_fails = 1;
    holds = 0;
    look_font_chosen();
    change_runs();
    assert(!strcmp(font_drawn, "new") && look_problem(PANE_FONT));
    nothing_left(before);
    presses_done();
    module_load_fails = 0;
    /* No page and no timers: the steps follow at the turns of the message loop. */
    page_fails = timers_fail = 1;
    holds = 0;
    look_font_chosen();
    posts_run();
    assert(!page_shown);
    look_delivers(RV_OK);
    while (hold_waiting)
        hold_next();
    for (int turn = 0; font_change_runs(); turn++) {
        assert(turn < 10);
        posts_run();
    }
    assert(!strcmp(font_drawn, "third") && !look_problem(PANE_FONT));
    page_fails = timers_fail = 0;
    nothing_left(before);
    presses_done();

    /* A look whose file comes at once shows no page, a late one does. */
    page_pushes = 0;
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    assert(!page_pushes && !strcmp(look_state.active.id, id));
    nothing_left(before);
    presses_done();
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    presses_done();
    look_switch("", 1, ACCENT_DEFAULT, PANE_DARK);
    assert(timer_fires(late_over) && page_shown == 1);
    assert(!strcmp(page_message(NULL), "Applying Dark Mode Change…"));
    assert(bar_shown() < 0);
    look_delivers(RV_OK);
    assert(!look_state.active.dark);
    assert(timer_fires(slid));
    assert(look_state.active.dark);
    nothing_left(before);
    presses_done();
    /* None at sunset. */
    look_switch_quietly("", 0, ACCENT_DEFAULT);
    assert(!timer_fires(late_over));
    look_delivers(RV_OK);
    assert(!look_state.active.dark && page_pushes == 1);
    nothing_left(before);
    presses_done();
    /* A theme with another font: one page for both. */
    page_pushes = holds = font_step_at = 0;
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    font_wanted = "";
    assert(timer_fires(late_over));
    look_delivers(RV_OK);
    assert(bar_shown() < 0);
    assert(timer_fires(slid) && font_change_runs() &&
           !strcmp(look_state.active.id, id));
    /* Long after the page has slid in. */
    settles_at = Clock_GetMicroseconds() - 1000000;
    look_delivers(RV_OK);
    assert((int32_t)(settles_at - Clock_GetMicroseconds()) > 0);
    while (hold_waiting)
        hold_next();
    /* The steps wait until the bar is in the place of the second line. */
    assert(bar_shown() == FILES_PERCENT && !font_step_at);
    change_runs();
    assert(page_pushes == 1 && !font_drawn[0]);
    nothing_left(before);
    presses_done();

    /* An accent waits for the disk too. */
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    presses_done();
    setting_ints[KEY_ACCENT] = ACCENT_FIRST;
    look_accent(ACCENT_FIRST);
    assert(work_waiting.work && style_accent() == ACCENT_DEFAULT && latch_held());
    look_accent(ACCENT_FIRST + 1);
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    assert(style_accent() == ACCENT_FIRST && !look_state.active.id[0]);
    nothing_left(before);
    presses_done();

    /* A font that waits for a glyph pass is not lost to an accent that waits. */
    font_wanted = "new";
    font_settled = 0;
    look_font_chosen();
    font_settled = 1;
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 2;
    look_accent(ACCENT_FIRST + 2);
    assert(timer_fires(font_retry) && !font_change_runs());
    /* Reset All Settings meanwhile. */
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 3;
    look_follow(FOLLOW_LOAD);
    look_delivers(RV_OK);
    assert(style_accent() == ACCENT_FIRST + 3);
    presses_done();
    holds = 0;
    assert(timer_fires(font_retry) && font_change_runs());
    change_runs();
    assert(!strcmp(font_drawn, "new"));
    nothing_left(before);
    presses_done();
    /* A theme's font that waits for a glyph pass has the page as well. */
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    font_wanted = "third";
    font_settled = 0;
    look_delivers(RV_OK);
    assert(!strcmp(look_state.active.id, id) && !font_change_runs());
    font_settled = 1;
    presses_done();
    holds = 0;
    assert(timer_fires(font_retry) && font_change_runs());
    change_runs();
    assert(!strcmp(font_drawn, "third"));
    nothing_left(before);
    presses_done();
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    look_delivers(RV_OK);
    presses_done();
    /* The theme's file is closed while the page slides in. */
    look_switch(id, 0, ACCENT_DEFAULT, PANE_THEME);
    assert(timer_fires(late_over));
    look_delivers(RV_OK);
    assert(waiting && !open_files);
    assert(timer_fires(slid) && !strcmp(look_state.active.id, id));
    nothing_left(before);
    presses_done();
    /* A computer has asked for the disk: the switch reads at once. */
    host_app[App_disk_mode_state] = DiskModeState_Requested;
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    assert(!work_waiting.work && !look_state.active.id[0]);
    host_app[App_disk_mode_state] = DiskModeState_Idle;
    nothing_left(before);
    presses_done();
    font_wanted = "";
    look_font();
    presses_done();

    /* Unload while the steps run: the letters are there afterwards. */
    font_wanted = "new";
    font_switches = holds = 0;
    look_font_chosen();
    posts_run();
    look_delivers(RV_OK);
    while (hold_waiting)
        hold_next();
    assert(timer_fires(slid) && font_change_runs());
    look_unload();
    assert(font_switches == 1 && !font_drawn[0]);
    assert(!timer_fires(steps));
    nothing_left(before);
    loaded &= ~(1u << FONTS_MODULE);
    in_use &= ~(1u << FONTS_MODULE);
    work_waits = holds_wait = slice_clock = 0;
    font_wanted = "";
    reset_choices();
}

/* The message loop runs dry: a font that changes behind the page is there. */
static void change_settles(void)
{
    if (font_change_runs())
        change_runs();
    latch_unload();
}

static void choose_theme(const char *id)
{
    writes_are_the_switchs = 1;
    look_select(id);
    change_settles();
    writes_are_the_switchs = 0;
    assert(!strcmp(look_state.active.id, id) && !strcmp(theme_id_setting, id));
}

/* A theme's choices leave with it and come back with it. One without a record
 * starts on Theme. */
static void choices_contracts(void)
{
    static const char files_a[] = "Font A\0/a.ttf/";
    char id[RVT_ID_BYTES] = "example";
    reset_choices();
    /* Choices from before there were records belong to the stored theme. */
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 2;
    look_accent(ACCENT_FIRST + 2);
    change_settles();
    for (unsigned i = 1; i < CHOICES_KEPT; i++)
        setting_ints[choice_keys[i]] = 1;
    setting_ints[KEY_FONT] = FONT_OWN;
    font_by_setting = 1;
    font_drawn = "@chosen";
    rv_setting_write(NULL, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, files_a,
                     sizeof files_a);
    choose_theme(id);
    for (unsigned i = 0; i < CHOICES_KEPT; i++)
        assert(!setting_ints[choice_keys[i]]);
    assert(style_accent() == ACCENT_DEFAULT && bar_choice == BAR_THEME &&
           layout_choice == LAYOUT_THEME && cover_choice == NP_COVER_THEME);
    uint8_t font[255];
    /* The font of the new theme's choice, in the same switch. */
    assert(!font_drawn[0] && font_loads && font_choices);
    assert(!rv_setting_read(NULL, KEY_FONT_FILES, font, sizeof font));
    /* The theme never left Theme: only Classic has a record. */
    assert(blob_count == 3);
    choose_theme("");
    assert(style_accent() == ACCENT_FIRST + 2 &&
           setting_ints[KEY_ACCENT] == ACCENT_FIRST + 2 &&
           setting_ints[KEY_FONT] == FONT_OWN && !strcmp(font_drawn, "@chosen") &&
           bar_choice == BAR_SQUARE &&
           setting_ints[KEY_COVER_CORNERS] == CORNERS_SQUARE && blob_count == 3);
    assert(rv_setting_read(NULL, KEY_FONT_FILES, font, sizeof font) == sizeof files_a &&
           !memcmp(font, files_a, sizeof files_a));

    /* Each has its own; a choice taken back to Theme is kept too. */
    choose_theme(id);
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 4;
    look_accent(ACCENT_FIRST + 4);
    change_settles();
    choose_theme("");
    assert(style_accent() == ACCENT_FIRST + 2);
    choose_theme(id);
    assert(style_accent() == ACCENT_FIRST + 4);
    setting_ints[KEY_ACCENT] = ACCENT_DEFAULT;
    look_accent(ACCENT_DEFAULT);
    change_settles();
    choose_theme("");
    choose_theme(id);
    assert(style_accent() == ACCENT_DEFAULT && !setting_ints[KEY_ACCENT]);

    /* Dark Mode keeps the theme and its choices. */
    setting_ints[KEY_SELECTION_BAR] = BAR_PILL;
    rv_setting_int_set(NULL, KEY_DARK, DARK_ON);
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    change_settles();
    assert(setting_ints[KEY_SELECTION_BAR] == BAR_PILL);

    /* Without memory for the switch the theme stays, and its choices do. */
    module_load_fails = 1;
    look_select("");
    change_settles();
    module_load_fails = 0;
    assert(!strcmp(theme_id_setting, id) &&
           setting_ints[KEY_SELECTION_BAR] == BAR_PILL &&
           setting_ints[KEY_ACCENT] == ACCENT_DEFAULT);

    /* Classic standing in for a lost file leaves the choices to the theme;
     * choosing Classic takes Classic's. */
    unreadable = "example";
    look_switch(id, 1, ACCENT_DEFAULT, PANE_DARK);
    change_settles();
    assert(!look_state.active.id[0] && !strcmp(theme_id_setting, id) &&
           setting_ints[KEY_SELECTION_BAR] == BAR_PILL);
    choose_theme("");
    assert(setting_ints[KEY_SELECTION_BAR] == BAR_SQUARE &&
           style_accent() == ACCENT_FIRST + 2);
    unreadable = NULL;
    choose_theme(id);
    assert(setting_ints[KEY_SELECTION_BAR] == BAR_PILL);
    /* Presses while the switch waits for its file are not the old theme's. */
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 4;
    look_accent(ACCENT_FIRST + 4);
    change_settles();
    work_waits = 1;
    look_select("");
    assert(work_waiting.work);
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 1;
    setting_ints[KEY_SELECTION_BAR] = BAR_ROUNDED;
    look_delivers(RV_OK);
    change_settles();
    work_waits = 0;
    assert(!before && style_accent() == ACCENT_FIRST + 2 &&
           setting_ints[KEY_SELECTION_BAR] == BAR_SQUARE);
    choose_theme(id);
    assert(style_accent() == ACCENT_FIRST + 4 &&
           setting_ints[KEY_SELECTION_BAR] == BAR_PILL);

    /* Another theme fails to load while Classic stands in: the theme stays
     * stored with its choices. */
    unreadable = "example";
    look_switch(id, 1, ACCENT_FIRST + 4, PANE_DARK);
    change_settles();
    module_load_fails = 1;
    look_select("");
    change_settles();
    module_load_fails = 0;
    assert(standing_in && !strcmp(theme_id_setting, id) &&
           setting_ints[KEY_SELECTION_BAR] == BAR_PILL &&
           setting_ints[KEY_ACCENT] == ACCENT_FIRST + 4);
    unreadable = NULL;
    look_switch(id, 1, ACCENT_FIRST + 4, PANE_DARK);
    change_settles();
    assert(!strcmp(look_state.active.id, id) && !standing_in);
    look_unload();

    /* The stored theme fails to load at boot: Classic shows and is stored. The
     * accent kept for it stays, though the screen has not got it. */
    memset(&look_state, 0, sizeof look_state);
    module_load_fails = 1;
    look_switch_at_load(id, 0, ACCENT_FIRST + 4);
    settings_write_back(0);
    change_settles();
    look_select(id); /* and once more */
    settings_write_back(0);
    module_load_fails = 0;
    change_settles();
    assert(!theme_id_setting[0] && !style_accent() &&
           setting_ints[KEY_ACCENT] == ACCENT_FIRST + 2);
    choose_theme(id);
    assert(style_accent() == ACCENT_FIRST + 4);
    choose_theme("");
    assert(style_accent() == ACCENT_FIRST + 2);
    /* An accent that cannot be put on is not kept. */
    setting_ints[KEY_ACCENT] = ACCENT_FIRST + 1;
    module_load_fails = 1;
    look_accent(ACCENT_FIRST + 1);
    module_load_fails = 0;
    change_settles();
    assert(setting_ints[KEY_ACCENT] == ACCENT_FIRST + 2);

    /* The file is missing at boot and Classic fails to load for it: the theme
     * keeps its accent. */
    choose_theme(id);
    look_unload();
    memset(&look_state, 0, sizeof look_state);
    unreadable = "example";
    module_load_fails = 1;
    look_switch_at_load(id, 0, ACCENT_FIRST + 4);
    change_settles();
    module_load_fails = 0;
    unreadable = NULL;
    assert(!strcmp(theme_id_setting, id) &&
           setting_ints[KEY_ACCENT] == ACCENT_FIRST + 4);
    look_switch(id, 0, ACCENT_FIRST + 4, PANE_THEME);
    change_settles();
    assert(style_accent() == ACCENT_FIRST + 4);

    /* Reset All Settings while a switch waits: nothing from before comes back. */
    work_waits = 1;
    look_select("");
    memset(theme_id_setting, 0, sizeof theme_id_setting);
    memset(setting_ints, 0, sizeof setting_ints);
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    blob_count = 0;
    look_follow(FOLLOW_LOAD);
    look_delivers(RV_OK);
    change_settles();
    work_waits = 0;
    assert(!setting_ints[KEY_ACCENT] && !style_accent());
    for (unsigned i = 0; i < blob_count; i++)
        assert(blobs[i].key == KEY_FONT_FILES && !blobs[i].bytes);
    look_unload();
    font_by_setting = 0;
    font_drawn = "";

    /* A record from before a setting was added reads it as Theme. */
    struct record r;
    int found;
    reset_choices();
    uint32_t slot = record_find(id, &r, &found);
    assert(!found && slot < SLOTS && !strcmp(r.id, id));
    r.values[0] = ACCENT_FIRST;
    r.values[1] = FONT_HELVETICA;
    rv_setting_write(NULL, (uint16_t)(KEY_CHOICES + slot), RV_SETTING_TYPE_BLOB, &r,
                     sizeof r.id + 1);
    memset(&r, 1, sizeof r);
    assert(record_find(id, &r, &found) == slot && found &&
           r.values[0] == ACCENT_FIRST && !r.values[1]);
    assert(choices_accent(id) == ACCENT_FIRST && choices_accent("") == ACCENT_DEFAULT);

    /* Another theme in the slot: the next one is taken, up to the last try. */
    blob_count = 0;
    for (uint32_t i = 0; i < TRIES; i++) {
        assert(record_find(id, &r, &found) == (slot + i) % SLOTS && !found);
        memset(&r, 0, sizeof r);
        r.id[0] = (char)('a' + i);
        rv_setting_write(NULL, (uint16_t)(KEY_CHOICES + (slot + i) % SLOTS),
                         RV_SETTING_TYPE_BLOB, &r, sizeof r);
    }
    assert(record_find(id, &r, &found) == SLOTS && !found && !r.values[0]);
    setting_ints[KEY_ACCENT] = ACCENT_FIRST;
    struct choices now;
    choices_read(&now);
    choices_swap(id, &now, "");
    assert(blob_count == TRIES + 1 && !setting_ints[KEY_ACCENT] && logged == 1);
    reset_choices();
    choices_apply();
}

/* Sunrise and sunset against NOAA's formula in double precision, in UTC. */
/* The schedule: night from the sunset minute to the sunrise minute, by the
 * clock in the time zone's city; the polar states; no zone is day. */
static void schedule_contracts(void)
{
    struct schedule s;
    /* Without a known zone: day, and the caption asks for one. */
    schedule_read(&s);
    assert(s.state == SCHEDULE_NO_ZONE && !schedule_night(&s));
    assert(!strcmp(schedule_caption(), "Set a Time Zone"));
    /* Berlin, 21 June: sunset 21:33 CEST, sunrise 04:43 (NOAA, within 3 minutes). */
    put16(host_zones + 90 * TimeZone_bytes + TimeZone_zone_id, 0x1234);
    memcpy(host_app + App_browser, &(uint8_t *){host_browser}, sizeof(void *));
    memcpy(host_browser + MediaBrowser_preferences, &(uint8_t *){host_preferences},
           sizeof(void *));
    put16(host_preferences + PreferencesFile_time_zone_id, 0x1234);
    clock_now[DateTime_hour] = 21, clock_now[DateTime_minute] = 0;
    clock_now[DateTime_day] = 21, clock_now[DateTime_month] = 6;
    put16(clock_now + DateTime_year, 2026);
    clock_zone = 60, clock_dst = 60;
    schedule_read(&s);
    assert(s.state == SCHEDULE_RISES && s.now == 21 * 60 && !schedule_night(&s));
    assert(abs(s.set - (21 * 60 + 33)) <= 3 && abs(s.rise - (4 * 60 + 43)) <= 3);
    clock_now[DateTime_hour] = (uint8_t)(s.set / 60),
    clock_now[DateTime_minute] = (uint8_t)(s.set % 60);
    schedule_read(&s);
    assert(schedule_night(&s)); /* the sunset minute itself */
    clock_now[DateTime_minute]--;
    schedule_read(&s);
    assert(!schedule_night(&s));
    clock_now[DateTime_hour] = (uint8_t)(s.rise / 60),
    clock_now[DateTime_minute] = (uint8_t)(s.rise % 60);
    schedule_read(&s);
    assert(!schedule_night(&s)); /* the sunrise minute is day */
    clock_now[DateTime_minute]--;
    schedule_read(&s);
    assert(schedule_night(&s));
    assert(!strcmp(schedule_caption(), "Sunset to Sunrise"));
    /* No city in Apple's zones lies beyond a polar circle, so the polar states
     * are checked on their own. */
    s.state = SCHEDULE_NEVER_RISES;
    assert(schedule_night(&s));
    s.state = SCHEDULE_NEVER_SETS;
    assert(!schedule_night(&s));
    /* No such zone: day, and the caption asks for one. */
    put16(host_preferences + PreferencesFile_time_zone_id, 0x7777);
    schedule_read(&s);
    assert(s.state == SCHEDULE_NO_ZONE && !schedule_night(&s));
    assert(!strcmp(schedule_caption(), "Set a Time Zone"));
    put16(host_preferences + PreferencesFile_time_zone_id, 0x1234);
    clock_now[DateTime_hour] = 23, clock_now[DateTime_minute] = 0;
}

/* Dark Mode: On and Off ask for themselves, Auto asks for the schedule's
 * night; a switch that shows what Auto asked for keeps Auto, one that cannot
 * writes the appearance on the screen. */
static void dark_mode_contracts(void)
{
    struct built light_only;
    char id[RVT_ID_BYTES];
    rv_setting_int_set(NULL, KEY_DARK, DARK_ON);
    assert(dark_mode_wanted() && !dark_mode_auto());
    rv_setting_int_set(NULL, KEY_DARK, DARK_OFF);
    assert(!dark_mode_wanted());
    rv_setting_int_set(NULL, KEY_DARK, DARK_AUTO);
    assert(dark_mode_auto() && dark_mode_wanted()); /* Berlin, 23:00 */
    clock_now[DateTime_hour] = 13;
    assert(!dark_mode_wanted());
    clock_now[DateTime_hour] = 23;

    memset(&look_state, 0, sizeof look_state);
    style_reset();
    set_dark(0);
    theme_id_setting[0] = 0;
    unreadable = NULL;
    redraws = 0;
    look_switch("", dark_mode_wanted(), ACCENT_DEFAULT, PANE_DARK);
    assert(look_state.active.dark && setting_ints[KEY_DARK] == DARK_AUTO);
    assert(!strcmp(dark_mode_caption(), "Sunset to Sunrise"));
    latch_unload();
    /* A light-only theme at night: the screen stays light and the setting says Off. */
    build_light_only(&light_only, PROVIDED_ID, "Day");
    provided = &light_only;
    memset(id, 0, sizeof id);
    strcpy(id, PROVIDED_ID);
    look_switch(id, dark_mode_wanted(), ACCENT_DEFAULT, PANE_THEME);
    assert(!look_state.active.dark && setting_ints[KEY_DARK] == DARK_OFF &&
           !dark_mode_auto());
    assert(!strcmp(dark_mode_caption(), "Theme only supports light mode"));
    latch_unload();
    look_switch("", 0, ACCENT_DEFAULT, PANE_THEME);
    assert(!strcmp(dark_mode_caption(), "Always Light"));
    latch_unload();
    look_unload();
    provided = NULL;
}

/* LoadShowcases' split as the firmware does it, for the budget rule. */
static void apple_split(const uint32_t albums[4], uint32_t total, uint32_t budgets[4])
{
    int32_t rest = (int32_t)total, shared = 0;
    for (uint32_t i = 0; i < 4; i++) {
        budgets[i] = 0;
        if (!albums[i])
            continue;
        if (albums[i] <= (uint32_t)MediaArtworkShowcaseAlbumLimit[i]) {
            budgets[i] = blocks_for(albums[i], i);
            rest -= (int32_t)budgets[i];
        } else {
            shared++;
        }
    }
    if (shared <= 0 || rest <= 0)
        return;
    int32_t seen = 0;
    for (uint32_t i = 0; i < 4; i++)
        if (albums[i] > (uint32_t)MediaArtworkShowcaseAlbumLimit[i])
            budgets[i] = (uint32_t)(rest / shared + (++seen <= rest % shared));
}

/* Menu Covers Off: slot 0's share is what Apple's split gives it, and the
 * total lowered by it gives every other showcase what it gets with slot 0 in.
 * Turned off, the audio showcase is taken apart under the provider's lock
 * after Stop; turned on, covers come back by an offer or, on the main menu,
 * an idle reload. */
static void covers_contracts(void)
{
    static const uint32_t counts[] = {0, 1, 3, 8, 9, 12, 13, 40};
    for (uint32_t total = 1; total <= 14; total++)
        for (uint32_t a = 0; a < 8; a++)
            for (uint32_t v = 0; v < 8; v++)
                for (uint32_t p = 0; p < 8; p += 3)
                    for (uint32_t f = 0; f < 8; f += 2) {
                        uint32_t albums[4] = {counts[a], counts[v], counts[p],
                                              counts[f]};
                        uint32_t with[4], without[4];
                        apple_split(albums, total, with);
                        assert(audio_blocks(albums, total) == with[0]);
                        albums[0] = 0;
                        apple_split(albums, total - with[0], without);
                        assert(!memcmp(with + 1, without + 1,
                                       sizeof with - sizeof with[0]));
                    }

    static uint8_t session;
    MediaArtworkProvider = host_provider;
    RV_FIELD(host_provider, MediaArtworkProvider_state, uint8_t) = 3;
    RV_FIELD(host_provider + MediaArtworkProvider_windows,
             MediaArtworkShowcaseWindow_count, int32_t) = 9;
    RV_FIELD(host_provider, MediaArtworkProvider_albums_total, int32_t) = 15;
    RV_FIELD(host_provider, MediaArtworkProvider_current_slot, int8_t) = 0;
    RV_FIELD(host_provider + MediaArtworkProvider_showcases,
             MediaArtworkShowcase_session, void *) = &session;
    audio_albums = 1;
    shown = -1;
    dropped = 0;
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_LOAD);
    assert(!provider_stops);
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_ROW);
    assert(provider_stops == 1 && sessions_deleted == 1 && !locks_held &&
           !audio_albums && dropped);
    assert(!RV_FIELD(host_provider + MediaArtworkProvider_showcases,
                     MediaArtworkShowcase_session, void *));
    assert(RV_FIELD(host_provider, MediaArtworkProvider_albums_total, int32_t) == 6);
    assert(RV_FIELD(host_provider, MediaArtworkProvider_current_slot, int8_t) == -1);
    menu_covers_follow(FOLLOW_ROW);
    assert(provider_stops == 1);

    /* The row and a look offer a reload. Every switch on waits until the
     * iPod is idle and nothing plays. */
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_ROW);
    assert(reload_offers == 1 && idle_timer);
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_LOOK);
    assert(!idle_timer);
    menu_covers_set(COVERS_THEME);
    menu_covers_follow(FOLLOW_LOOK);
    assert(reload_offers == 2 && idle_timer);
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_LOOK);
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_SCHEDULE);
    assert(reload_offers == 2 && idle_timer);
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_ROW);
    assert(!idle_timer);
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_LOAD);
    assert(reload_offers == 2 && idle_timer);
    idle_ms = IDLE_RELOAD_MS - 1;
    idle_check(NULL);
    assert(!reloads && idle_timer);
    idle_ms = IDLE_RELOAD_MS;
    host_player[MediaPlayer_play_state] = 1;
    idle_check(NULL);
    assert(!reloads && idle_timer);
    host_player[MediaPlayer_play_state] = 2;
    on_main = 0;
    idle_check(NULL);
    assert(!reloads && idle_timer);
    on_main = 1;
    reload_result = RV_NOT_READY;
    idle_check(NULL);
    assert(reloads == 1 && idle_timer);
    reload_result = RV_OK;
    idle_check(NULL);
    assert(reloads == 2 && !idle_timer);

    /* An offer that cannot open keeps the idle reload. Turned off, nothing
     * waits. */
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_ROW);
    dropped = 1;
    offer_result = RV_NOT_READY;
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_ROW);
    assert(reload_offers == 3 && idle_timer);
    offer_result = RV_OK;
    menu_covers_set(COVERS_OFF);
    idle_check(NULL);
    assert(reloads == 2 && !idle_timer);

    /* Nothing left out, nothing to reload: a library without song artwork. */
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_LOOK);
    dropped = 0;
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_ROW);
    menu_covers_set(COVERS_OFF);
    menu_covers_follow(FOLLOW_ROW);
    menu_covers_set(COVERS_ON);
    menu_covers_follow(FOLLOW_SCHEDULE);
    assert(reload_offers == 3 && !idle_timer);
    menu_covers_set(COVERS_THEME);
    shown = -1;
    dropped = 0;
    MediaArtworkProvider = NULL;
}

/* Applies one resource of an instance to a pane. */
static void apply_layout(uint8_t *manager, uint32_t screen, uint32_t layout,
                         const uint32_t *instance, uint32_t type)
{
    static uint8_t pane[View_bytes];
    RV_FIELD(manager, LayoutManager_screen, uint32_t) = screen;
    RV_FIELD(manager, LayoutManager_layout, uint32_t) = layout;
    apply_resources(manager, screen, pane, instance, NULL, type, 1);
}

static void layout_contracts(void)
{
    static const uint32_t full[] = {
        RES_MainMenus_Main_Screen, RES_MainMenus_Music_Screen, RES_VideosMenu_Screen,
        RES_PhotosMenu_Screen,     RES_No_Photos_Screen,       RES_ExtrasMenu_Screen,
        RES_Calendar_Menu_Screen};
    static const uint32_t split[] = {RES_SettingsMenu_Main_Screen,
                                     RES_Settings_DateTime_Screen, RES_FirstBoot_Screen,
                                     0};
    for (unsigned i = 0; i < RV_COUNT(full); i++)
        assert(full_width_screen(full[i]));
    for (unsigned i = 0; i < RV_COUNT(split); i++)
        assert(!full_width_screen(split[i]));
    assert(full_width_layout(RES_StatusBarWhite_Template_HalfWidth) ==
           RES_StatusBarWhite_Template_FullWidth);
    assert(full_width_layout(RES_SettingsList_Template_HalfWidth) ==
           RES_SettingsList_Template_FullWidth);
    assert(full_width_layout(RES_StatusBarWhite_Template_FullWidth) ==
           RES_StatusBarWhite_Template_FullWidth);
    assert(full_width_layout(0) == 0);

    /* A hook that does not bind leaves none behind. */
    int before = binds, timers_before = timers;
    menu_layout_set(LAYOUT_FULL);
    bind_failures_at = before + 4;
    menu_layout_follow();
    assert(!hooked && binds == before);
    bind_failures_at = 0;
    int refreshes = menu_refreshes;
    menu_layout_follow();
    assert(hooked && binds == before + (int)RV_COUNT(layout_hooks));
    menu_layout_follow();
    assert(menu_refreshes == refreshes + 1);

    static uint8_t manager[LayoutManager_transition_window + sizeof(void *)];
    uint32_t list[4] = {0}, pane[4] = {0};
    list[SsinInstance_template / 4] = RES_SettingsList_Template;
    list[SsinInstance_layout_events_id / 4] = RES_SettingsList_Template_HalfWidth;
    pane[SsinInstance_template / 4] = RES_ExtrasPreview_Lock_Template;

    /* Into Extras from nowhere: full width, and the pane goes at once. */
    apply_layout(manager, RES_ExtrasMenu_Screen, 1, list, Resource_VLyt);
    assert(passed[3] != (uint32_t)(uintptr_t)list && list_full && !widening);
    assert(list[SsinInstance_layout_events_id / 4] ==
           RES_SettingsList_Template_HalfWidth);
    apply_layout(manager, RES_ExtrasMenu_Screen, 1, pane, Resource_VCvs);
    assert(pane_moves == 1 && pane_offset == SCREEN_WIDTH);
    apply_layout(manager, RES_ExtrasMenu_Screen, 2, pane, Resource_VCvs);
    assert(pane_moves == 1);

    /* Into Settings: stock layout, the pane is back, the bar follows the list. */
    apply_layout(manager, RES_SettingsMenu_Main_Screen, 3, list, Resource_VLyt);
    assert(passed[3] == (uint32_t)(uintptr_t)list && !list_full);
    apply_layout(manager, RES_SettingsMenu_Main_Screen, 3, pane, Resource_VCvs);
    assert(pane_moves == 2 && !pane_offset);
    bar_edge(0, 0, 0, 200, NULL, 135, 1);
    assert(passed[3] == SLIDE_MS - EDGE_IN_MS && passed[4] == EDGE_IN_MS);
    bar_edge(0, 0, 0, SLIDE_MS, NULL, 0, 1);
    assert(passed[3] == SLIDE_MS && passed[4] == 0);

    /* Back: the pane stays until the slide is over. */
    apply_layout(manager, RES_ExtrasMenu_Screen, 4, list, Resource_VLyt);
    assert(widening && timers == timers_before + 1);
    apply_layout(manager, RES_ExtrasMenu_Screen, 4, pane, Resource_VCvs);
    assert(!pane_offset);
    bar_edge(0, 0, 0, 200, NULL, 135, 1);
    assert(passed[3] == EDGE_OUT_MS && passed[4] == 0);
    widened(NULL);
    timers--;
    assert(!widening && pane_offset == SCREEN_WIDTH);

    /* A slide cut short by the next layout: into Settings during the way back. */
    apply_layout(manager, RES_SettingsMenu_Main_Screen, 5, pane, Resource_VCvs);
    apply_layout(manager, RES_ExtrasMenu_Screen, 6, pane, Resource_VCvs);
    assert(widening && !pane_offset);
    apply_layout(manager, RES_SettingsMenu_Main_Screen, 7, pane, Resource_VCvs);
    assert(!widening && timers == timers_before && !pane_offset);

    /* The lists' clips open; the clip animation does not run. */
    passed[0] = 0xdead;
    list_clips(1, host_provider, host_player, 0, NULL);
    assert(passed[0] == 0xdead);
    assert(RV_FIELD(list_window, Window_clip + 12, int32_t) == SCREEN_WIDTH);

    /* Pictures that start in the pane slide in from the edge and out to it. */
    list_full = 1;
    next_result = InstanceStyle_FromPane;
    assert(enter_style(manager, 0, 0, 0, NULL) == InstanceStyle_SlideRight);
    list_full = 0;
    assert(enter_style(manager, 0, 0, 0, NULL) == InstanceStyle_FromPane);
    assert(leave_style(manager, 0, 0, 0, NULL) == InstanceStyle_FromPane);
    RV_FIELD(manager, LayoutManager_screen, uint32_t) = RES_ExtrasMenu_Screen;
    assert(leave_style(manager, 0, 0, 0, NULL) == InstanceStyle_SlideRightLayer2);
    /* The pane's background leaves at once when the menu itself is a copy. */
    next_result = InstanceStyle_StillLayer2;
    assert(leave_style(manager, 0, 0, 0, NULL) == InstanceStyle_StillLayer2);
    RV_FIELD(manager, LayoutManager_transition_window, void *) = manager;
    assert(leave_style(manager, 0, 0, 0, NULL) == InstanceStyle_InPlace);

    /* Full width hides the covers without freeing them. */
    next_result = 0x600d;
    menu_covers_set(COVERS_ON);
    assert(menu_covers_enabled() && !menu_covers_query(0, 0, NULL));
    assert(menu_covers_query(0, 1, NULL) == 0x600d);

    /* Turned off, nothing stays behind. */
    apply_layout(manager, RES_ExtrasMenu_Screen, 8, pane, Resource_VCvs);
    widened(NULL);
    timers--;
    list_full = 1;
    menu_layout_set(LAYOUT_SPLIT);
    menu_layout_follow();
    /* A full-width menu on screen keeps its pane away until the next layout. */
    assert(hooked && !menu_layout_full() && pane_offset);
    apply_layout(manager, RES_ExtrasMenu_Screen, 9, list, Resource_VLyt);
    assert(passed[3] == (uint32_t)(uintptr_t)list && !list_full);
    apply_layout(manager, RES_ExtrasMenu_Screen, 9, pane, Resource_VCvs);
    assert(!pane_offset);
    menu_layout_follow();
    assert(!hooked && binds == before && timers == timers_before && !pane_offset);
    assert(menu_covers_query(0, 0, NULL) == 0x600d);
    menu_layout_set(LAYOUT_THEME);
    menu_covers_set(COVERS_THEME);
}

static void draw_bar(int width, int height)
{
    int32_t source[] = {0, 0, height, width};
    int32_t target[] = {BAR_MARGIN, BAR_MARGIN, height + BAR_MARGIN,
                        width + BAR_MARGIN};
    static uint8_t bitmap[Bitmap_bytes], context[GraphicsContext_bytes + 4];
    RV_FIELD(context, GraphicsContext_bitmap, void *) = bitmap;
    memset(bar_drawn, 0, sizeof bar_drawn);
    static struct rounded state;
    rounded = &state;
    in_rounded_list = 1;
    assert(copy_bar(context, context, source, target, NULL, 255, 0) == 0);
    in_rounded_list = 0;
    rounded = NULL;
}

/* The bar covers what its curve says, is the same on both sides, stays inside
 * its row and leaves the spare pixel of a higher row empty. */
static void bar_shape_contracts(void)
{
    static const int heights[] = {23, 24, 42, 43, 53, 54}, widths[] = {152, 312};
    for (int r = 1; r <= RVT_SELECTION_RADIUS_MAX; r++)
        for (unsigned h = 0; h < RV_COUNT(heights); h++)
            for (unsigned w = 0; w < RV_COUNT(widths); w++) {
                int height = heights[h], width = widths[w];
                int spare = height == 24 || height == 43 || height == 54;
                int bar = height - spare, corner = bar > 23 && r > 10 ? 10 : r;
                for (int i = 0; i < height; i++)
                    bar_picture[i] = 255;
                bar_radius = r;
                draw_bar(width, height);
                for (int y = 0; y < height + 2 * BAR_MARGIN; y++)
                    for (int x = 0; x < width + 2 * BAR_MARGIN; x++) {
                        int bx = x - BAR_MARGIN, by = y - BAR_MARGIN;
                        int inside = bx >= 0 && bx < width && by >= 0 && by < bar;
                        int want =
                            inside ? (int)corners_coverage(bx, by, width, bar, corner)
                                   : 0;
                        assert(abs(bar_drawn[y][x] - want) <= 2);
                    }
                /* The light line follows the curve: each column starts with it. */
                for (int i = 0; i < height; i++)
                    bar_picture[i] = i ? 0 : 255;
                draw_bar(width, height);
                assert(bar_drawn[BAR_MARGIN][BAR_MARGIN + width / 2] == 255);
                assert(bar_drawn[BAR_MARGIN + bar / 2][BAR_MARGIN + width / 2] == 0);
                for (int x = 0; x < corner; x++) {
                    int y = 0;
                    while (!corner_coverage(x, y, corner))
                        y++;
                    assert(abs(bar_drawn[BAR_MARGIN + y][BAR_MARGIN + x] -
                               (int)corner_coverage(x, y, corner)) <= 2);
                }
                for (int y = 0; y < height; y++)
                    for (int x = 0; x < corner; x++)
                        assert(bar_drawn[BAR_MARGIN + y][BAR_MARGIN + x] ==
                               bar_drawn[BAR_MARGIN + y][BAR_MARGIN + width - 1 - x]);
            }
    bar_radius = 0;
    int32_t rect[] = {0, 0, 23, 152};
    assert(copy_bar(host_player, host_power, rect, rect, NULL, 255, 0) == 0x600d);
}

/* Pixel_Mix for one channel over an opaque pixel. */
static uint32_t apple_mix(uint32_t under, uint32_t top, uint32_t alpha)
{
    int d = (int)(under + (under > 127)), s = (int)(top + (top > 127));
    int out = d + ((s - d) * (int)(alpha + (alpha > 127)) >> 8);
    return (uint32_t)(out - (out > 127));
}

/* A corner pixel mixed without Apple's copy is the one Apple's copy draws. It
 * keeps to the clip, and a pixel that is not opaque goes to Apple's copy. */
static void bar_pixel_contracts(void)
{
    uint32_t picture[2], screen[2];
    const int32_t rect[4] = {0, 0, 1, 2};
    struct bar b = {.to = host_player,
                    .from = host_power,
                    .source = rect,
                    .target = rect,
                    .picture = (const uint8_t *)picture,
                    .screen = (uint8_t *)screen,
                    .picture_stride = 8,
                    .screen_stride = 8,
                    .bottom = 1,
                    .right = 2};
    for (uint32_t alpha = 1; alpha < 256; alpha++)
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t j = (i * 167 + alpha) & 255, k = (i * 59 + 3 * alpha) & 255;
            picture[1] = 0xff000000 | i << 16 | j << 8 | k;
            screen[1] = 0xff000000 | j << 16 | k << 8 | i;
            uint32_t want = 0xff000000 | apple_mix(j, i, alpha) << 16 |
                            apple_mix(k, j, alpha) << 8 | apple_mix(i, k, alpha);
            bar_pixel(&b, 0, 0, 1, alpha);
            assert(screen[1] == want);
        }
    screen[0] = screen[1] = 0xff123456;
    bar_pixel(&b, 0, 0, 1, 0);
    b.right = 1;
    bar_pixel(&b, 0, 0, 1, 255);
    b.right = 2;
    b.top = 1;
    bar_pixel(&b, 0, 0, 0, 255);
    assert(screen[0] == 0xff123456 && screen[1] == 0xff123456);
    b.top = 0;
    memset(bar_drawn, 0, sizeof bar_drawn);
    bar_picture[0] = 200;
    screen[0] = 0;
    bar_pixel(&b, 0, 0, 0, 255);
    assert(!screen[0] && bar_drawn[0][0] == 200);
}

/* Every changed constraint goes back to Apple's value, whatever shape was on
 * the screen before. */
static void row_contracts(void)
{
    static uint8_t cell[View_bytes + 0x200], stock[sizeof cell];
    static const int radii[] = {6, 11, 1, 0};
    uint32_t *c = &RV_FIELD(cell, View_constraints, uint32_t);

    /* Row heights. */
    for (unsigned i = 0; i < RV_COUNT(row_heights); i++) {
        c[ViewConstraints_bottom_mode / 4] = ViewEdgeMode_Height;
        c[ViewConstraints_bottom_offset / 4] = row_heights[i][0];
        for (unsigned k = 0; k < RV_COUNT(radii); k++) {
            bar_radius = radii[k];
            assert(row_height(cell) == row_heights[i][0]);
            assert(c[ViewConstraints_bottom_offset / 4] == row_heights[i][!!radii[k]]);
        }
    }
    c[ViewConstraints_bottom_offset / 4] = 80;
    assert(!row_height(cell) && c[ViewConstraints_bottom_offset / 4] == 80);

    /* A picture. */
    memset(cell, 0, sizeof cell);
    c[ViewConstraints_right_mode / 4] = ViewEdgeMode_ContentWidth;
    c[ViewConstraints_bottom_mode / 4] = ViewEdgeMode_ContentHeight;
    memcpy(stock, cell, sizeof cell);
    for (unsigned k = 0; k < RV_COUNT(radii); k++) {
        bar_radius = radii[k];
        text_inset = radii[k] == 11 ? 3 : 0;
        shape_picture(cell);
        assert(!bar_radius ||
               (WORD(cell, ViewConstraints_right_offset) == 44 &&
                WORD(cell, ViewConstraints_left_offset) == 4 - text_inset));
    }
    assert(!memcmp(cell, stock, sizeof cell));

    /* The highlighted title, and one with a padding of its own. */
    memset(cell, 0, sizeof cell);
    RV_FIELD(cell, MarqueeTextView_padding, int32_t) = TITLE_PADDING;
    memcpy(stock, cell, sizeof cell);
    for (unsigned k = 0; k < RV_COUNT(radii); k++) {
        bar_radius = radii[k];
        shape_title(cell);
        assert(RV_FIELD(cell, MarqueeTextView_padding, int32_t) +
                   WORD(cell, ViewConstraints_left_offset) ==
               TITLE_PADDING);
    }
    assert(!memcmp(cell, stock, sizeof cell));
    RV_FIELD(cell, MarqueeTextView_padding, int32_t) = 9;
    bar_radius = 6;
    shape_title(cell);
    assert(RV_FIELD(cell, MarqueeTextView_padding, int32_t) == 9);

    /* A separator line beside a picture and one beside text. */
    for (unsigned beside = 0; beside < 2; beside++) {
        memset(cell, 0, sizeof cell);
        c[ViewConstraints_left_reference / 4] = beside;
        for (unsigned k = 0; k < RV_COUNT(radii); k++) {
            bar_radius = radii[k];
            shape_line(cell, 44);
            assert(WORD(cell, ViewConstraints_right_offset) == (bar_radius ? -6 : 0));
        }
        assert(WORD(cell, ViewConstraints_left_offset) == 0);
    }

    /* An edge a screen put elsewhere stays there. */
    WORD(cell, ViewConstraints_left_offset) = 40;
    WORD(cell, ViewConstraints_right_offset) = -40;
    inset(cell, ViewConstraints_left_offset, SIDE_GAP, SIDE_GAP);
    inset(cell, ViewConstraints_right_offset, SIDE_GAP, SIDE_GAP);
    assert(WORD(cell, ViewConstraints_left_offset) == 40 &&
           WORD(cell, ViewConstraints_right_offset) == -40);
    bar_radius = text_inset = 0;

    /* The frame behind a list has the list's background only beside the bar. */
    static uint8_t frame[sizeof cell];
    memset(cell, 0, sizeof cell);
    RV_FIELD(cell, View_flags, uint32_t) = ViewFlags_BackgroundStyle;
    RV_FIELD(cell, View_background_color, uint32_t) = 0xff123456;
    for (unsigned k = 0; k < RV_COUNT(radii); k++) {
        bar_radius = radii[k];
        RV_FIELD(frame, View_flags, uint32_t) |= 1;
        shape_frame(frame, cell);
        assert(RV_FIELD(frame, View_flags, uint32_t) ==
               (bar_radius ? 1 | ViewFlags_BackgroundStyle : 1));
        assert(WORD(cell, ViewConstraints_top_offset) == (bar_radius ? END_GAP : 0) &&
               WORD(cell, ViewConstraints_bottom_offset) ==
                   (bar_radius ? -END_GAP : 0));
    }
    RV_FIELD(frame, View_flags, uint32_t) = ViewFlags_BackgroundStyle;
    shape_frame(frame, cell); /* one that was never shaped keeps its own */
    assert(RV_FIELD(frame, View_flags, uint32_t) == ViewFlags_BackgroundStyle);

    /* A picture is tinted before copy_picture draws it. */
    assert(row_hooks[0].handler == (void *)copy_picture && row_hooks[0].priority > 0);

    /* A plain view has no children, whatever lies behind it. */
    void *plain[View_vtable_bytes / 4] = {0};
    void *view[1 + 0x200 / sizeof(void *)];
    memset(view, 0x5a, sizeof view);
    view[0] = plain;
    assert(children(view) == 0);
}

/* Pixel (x, y) of the small picture over `under`, from the strip's rows. */
static uint32_t small_pixel(int x, int y, uint32_t under)
{
    int k = y % STRIP_SMALL, at = x * STRIP / STRIP_SMALL;
    const uint32_t *above = rounded->strip + k * PICTURE, *below = above + PICTURE;
    uint32_t down = 224 - (uint32_t)k * 64,
             along = 224 - (uint32_t)(x % STRIP_SMALL) * 64;
    uint32_t color = mix(mix(above[at], below[at], down),
                         mix(above[at + 1], below[at + 1], down), along);
    unsigned covered =
        corners_coverage(x, y, PICTURE_SMALL, PICTURE_SMALL, picture_radius);
    return (covered < 255 ? mix(color, under, covered) : color) | 0xff000000;
}

/* A picture changes only pixels inside the clip, whatever edge cuts it, and
 * those have the colours of small_pixel. */
static void picture_clip_contracts(void)
{
    enum { W = 60, H = 60, LEFT = 8, TOP = 7, SIDE = PICTURE_SMALL };

    static const int32_t clips[][4] = {
        {0, 0, H, W},  {20, 0, H, W},    {0, 21, H, W},        {0, 0, 30, W},
        {0, 0, H, 31}, {19, 22, 34, 40}, {TOP - 1, 0, TOP, W}, {0, LEFT + SIDE, H, W},
    };
    static uint32_t cut[H][W];
    static struct rounded state;
    rounded = &state;
    for (unsigned i = 0; i < RV_COUNT(state.strip); i++)
        state.strip[i] = 0xff000000 | i * 0x010305;
    for (picture_radius = 0; picture_radius <= RVT_ARTWORK_RADIUS_MAX; picture_radius++)
        for (unsigned c = 0; c < RV_COUNT(clips); c++) {
            const int32_t *clip = clips[c];
            for (int i = 0; i < H * W; i++)
                cut[i / W][i % W] = 0xff808080;
            for (int i = 0; i < STRIPS; i++)
                draw_strip((uint8_t *)cut, W * 4, clip, LEFT, TOP, i * STRIP_SMALL);
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    int px = x - LEFT, py = y - TOP;
                    int drawn_here = y >= clip[0] && x >= clip[1] && y < clip[2] &&
                                     x < clip[3] && px >= 0 && px < SIDE && py >= 0 &&
                                     py < SIDE;
                    assert(cut[y][x] ==
                           (drawn_here ? small_pixel(px, py, 0xff808080) : 0xff808080));
                    if (drawn_here &&
                        !corners_coverage(px, py, SIDE, SIDE, picture_radius))
                        assert(cut[y][x] == 0xff808080);
                }
        }
    picture_radius = 0;
    rounded = NULL;
}

/* What the row and a theme ask for, and what stays after a hook that fails. */
static void bar_choice_contracts(void)
{
    uint8_t prefix[RVT_STYLE_BYTES];
    static const uint8_t roles[RVT_ROLES][3] = {{0}};
    int before = binds;
    style_reset();
    list_rows_set(BAR_THEME);
    list_rows_follow();
    assert(!bar_radius && !picture_radius && binds == before);
    list_rows_set(BAR_ROUNDED);
    list_rows_follow();
    assert(bar_radius == 6 && picture_radius == 4 && shape_radius == 6 &&
           shape_margin == SIDE_GAP && text_inset == 0);
    assert(binds == before + (int)RV_COUNT(row_hooks));
    list_rows_set(BAR_PILL);
    list_rows_follow();
    assert(bar_radius == 11 && picture_radius == 6 && text_inset == 3);
    assert(binds == before + (int)RV_COUNT(row_hooks));

    prefix_custom(prefix, roles, 0, 0, NULL);
    prefix[RVT_STYLE_ARTWORK_RADIUS] = 5; /* round pictures need a round bar */
    assert(!style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 12;
    assert(!style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 11;
    assert(style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 15 << 4 | 11; /* Now Playing's bar */
    assert(!style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 14 << 4 | 11;
    assert(style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 14 << 4; /* does not round the selection bar */
    assert(!style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_BAR_RADII] = 11;
    prefix[RVT_STYLE_ARTWORK_RADIUS] = 0;
    prefix[RVT_STYLE_COVER_RADIUS] = 65;
    assert(!style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_COVER_RADIUS] = 64; /* a square bar has round covers too */
    prefix[RVT_STYLE_BAR_RADII] = 0;
    assert(style_valid(prefix, RVT_CATALOG_MAX));
    prefix[RVT_STYLE_COVER_RADIUS] = 0;
    prefix[RVT_STYLE_BAR_RADII] = 14 << 4 | 8;
    style_set(prefix, 1);
    assert(style_playback_radius() == 14);
    list_rows_follow();
    assert(bar_radius == 11); /* the row outranks the theme */
    list_rows_set(BAR_THEME);
    list_rows_follow();
    assert(bar_radius == 8 && picture_radius == 4);
    prefix[RVT_STYLE_ARTWORK_RADIUS] = 1; /* square pictures */
    style_set(prefix, 1);
    list_rows_follow();
    assert(bar_radius == 8 && picture_radius == 0);
    prefix[RVT_STYLE_ARTWORK_RADIUS] = 23;
    style_set(prefix, 1);
    list_rows_follow();
    assert(bar_radius == 8 && picture_radius == 22);
    list_rows_set(BAR_SQUARE);
    list_rows_follow();
    assert(!bar_radius && !picture_radius && binds == before && !shape_radius &&
           !rounded);
    style_reset();

    list_rows_set(BAR_PILL);
    bind_failures_at = before + 4;
    list_rows_follow();
    bind_failures_at = 0;
    assert(!bar_radius && !picture_radius && binds == before && !shape_radius);
    list_rows_follow();
    assert(bar_radius == 11);
    list_rows_restore();
    assert(!bar_radius && binds == before && !rounded);

    /* Another extension holds the shape: Apple's rows, without its padding. */
    shape_radius = 11;
    shape_held = 1;
    list_rows_follow();
    assert(!bar_radius && !picture_radius && !text_inset && binds == before &&
           !rounded);
    shape_radius = shape_held = 0;
    list_rows_set(BAR_THEME);
}

/* Which modules are there: none for Apple's look, and on a hard disk those a setting
 * alone can ask for. */
static void parts_contracts(void)
{
    enum { ROTATION_RATE = 217, MODEL = 27 };

    unsigned all_parts = 1u << THEMED_MODULE | 1u << CORNERS_MODULE |
                         1u << ROWS_MODULE | 1u << GLASS_MODULE | 1u << LAYOUT_MODULE;
    unsigned before = loaded;

    static const struct {
        uint16_t rate;
        const char *model; /* two characters a word, the first in the high byte */
        int flash;
    } drives[] = {{1, "", 1},
                  {0x100, "MK1634GAL", 1},
                  {0x1068, "Flash", 0},
                  {0, "", 0},
                  {0, "TOSHIBA MK1634GAL", 0},
                  {0, "HS12YHA", 0},
                  {0, "SAMSUNG HS082HB", 0},
                  {0, "Generic MK2 card", 0},
                  {0, "SD Card MKS", 1}};

    for (unsigned i = 0; i < RV_COUNT(drives); i++) {
        memset(host_drive, 0, sizeof host_drive);
        host_drive[ROTATION_RATE] = drives[i].rate;
        for (unsigned c = 0; drives[i].model[c]; c++)
            host_drive[MODEL + c / 2] |=
                (uint16_t)(drives[i].model[c] << (c % 2 ? 0 : 8));
        loaded = in_use = 0;
        parts_load();
        assert(loaded == (drives[i].flash ? 0 : all_parts));
    }
    /* On flash the Appearance menu has them all once its read is through. Those that no
     * setting asked for go after it. */
    static const struct rv_context menu;
    int open_before = open_files, allocated = allocations;
    loaded = in_use = 0;
    work_waits = 1;
    parts_opened(&menu);
    parts_opened(&menu);
    assert(!loaded && !work_waiting.work && next_part);
    wake_begin(NULL);
    parts_opened(&menu);
    assert(!loaded && !next_part && work_waiting.work && allocations == allocated + 1);
    look_delivers(RV_OK);
    for (unsigned i = 0; i < RV_COUNT(by_setting); i++)
        load_next(NULL);
    assert(loaded == all_parts && open_files == open_before &&
           allocations == allocated);
    /* None of them is one that a look has. */
    assert(!part(CORNERS_MODULE, 0) && part(ROWS_MODULE, 1));
    parts_closed(&menu);
    leave(NULL);
    assert(loaded == 1u << ROWS_MODULE);
    parts_opened(&menu);
    parts_closed(&menu); /* before it slid in */
    assert(!next_part);
    parts_opened(&menu);
    wake_begin(NULL);
    parts_closed(&menu); /* before the read was through */
    /* The read keeps its file. It loads nothing for a menu that is gone. */
    assert(open_files == open_before + 1);
    look_delivers(RV_OK);
    leave(NULL);
    assert(loaded == 1u << ROWS_MODULE && open_files == open_before &&
           allocations == allocated);
    /* The Theme list borrows the colours; they go with the menu, unless a look or a
     * setting took them meanwhile, before the read was through or between two parts. */
    loaded = in_use = 0;
    parts_opened(&menu);
    wake_begin(NULL);
    assert(part_borrow(THEMED_MODULE) && !part(THEMED_MODULE, 0));
    parts_closed(&menu);
    parts_opened(&menu); /* the same read serves it */
    assert(!next_part);
    parts_closed(&menu);
    look_delivers(RV_OK);
    leave(NULL);
    assert(!loaded);
    parts_opened(&menu);
    wake_begin(NULL);
    assert(part(THEMED_MODULE, 1) && part(GLASS_MODULE, 1));
    look_delivers(RV_OK);
    assert(loaded == (1u << THEMED_MODULE | 1u << GLASS_MODULE | 1u << CORNERS_MODULE));
    parts_closed(&menu);
    assert(!next_part && letting_go);
    parts_opened(&menu); /* again within the two seconds */
    assert(!letting_go && next_part);
    parts_closed(&menu);
    leave(NULL);
    assert(loaded == (1u << THEMED_MODULE | 1u << GLASS_MODULE) &&
           open_files == open_before && allocations == allocated);
    work_waiting.work = NULL;
    work_waits = 0;
    /* On flash one loads when a setting asks for it. Without memory for it covers and
     * bars stay square, and the next change tries again. */
    loaded = in_use = 0;
    style_reset();
    list_rows_set(BAR_SQUARE);
    cover_corners_set(CORNERS_SQUARE);
    look_follow(FOLLOW_LOOK);
    assert(!loaded);
    load_failures = all_parts;
    list_rows_set(BAR_PILL);
    cover_corners_set(CORNERS_ROUNDED);
    menu_layout_set(LAYOUT_FULL);
    glass_choose(GLASS_ON);
    look_follow(FOLLOW_LOOK);
    assert(!loaded && !bar_radius && !corners_hooked && !menu_layout_full() &&
           !style_state->glass_holds);
    /* The pane of the chosen value says why; there was memory, so the package file is
     * another one. */
    rv_setting_int_set(NULL, KEY_COVER_CORNERS, CORNERS_ROUNDED);
    assert(!strcmp(cover_corners_trouble(NULL, CORNERS_ROUNDED), "Restart the iPod"));
    assert(!cover_corners_trouble(NULL, CORNERS_SQUARE));
    alloc_fails = 1;
    cover_corners_follow();
    assert(!strcmp(cover_corners_trouble(NULL, CORNERS_ROUNDED), "Not enough memory"));
    /* The menu loads it later: the setting takes effect. A part that still fails does
     * not hold up the ones after it. */
    load_failures = 1u << THEMED_MODULE | 1u << ROWS_MODULE;
    tried = 0;
    for (unsigned i = 0; i < RV_COUNT(by_setting); i++)
        load_next(NULL);
    assert(corners_hooked && menu_layout_full() && !bar_radius &&
           !cover_corners_trouble(NULL, CORNERS_ROUNDED));
    rv_setting_int_set(NULL, KEY_COVER_CORNERS, CORNERS_THEME);
    loaded &= ~(1u << GLASS_MODULE);
    load_failures = 1u << GLASS_MODULE;
    look_follow(FOLLOW_LOOK);
    assert(loaded == (all_parts & ~(1u << GLASS_MODULE | 1u << THEMED_MODULE)) &&
           bar_radius == 11 && corners_hooked && menu_layout_full());
    list_rows_set(BAR_THEME);
    cover_corners_set(CORNERS_THEME);
    menu_layout_set(LAYOUT_THEME);
    glass_choose(GLASS_THEME);
    look_follow(FOLLOW_LOOK);
    assert(!bar_radius && !corners_hooked && !menu_layout_full());
    loaded = before;
    in_use = ~0u;
    load_failures = 0;
}

int main(void)
{
    main_table.style = style_state;
    themed_load();
    corners = part(CORNERS_MODULE, 1);
    rv_module_entry(NULL);
    themed_entry(NULL);
    assert(main_module == &main_table && themed_module == &themed_table);
    build_bank();
    classic_load();

    reader_contracts();
    puts("PASS: theme file reader");
    switch_contracts();
    puts("PASS: switch and recovery");
    assets_contracts();
    puts("PASS: bitmaps for extensions");
    scan_contracts();
    puts("PASS: theme folder");
    classic_mapping();
    copied_view_text();
    accent_mapping();
    theme_mapping();
    bar_mapping();
    puts("PASS: colour mapping");
    tint_contracts();
    shade_contracts();
    flat_icon_contracts();
    retint_contracts();
    cover_contracts();
    cover_background_contracts();
    latch_contracts();
    picker_contracts();
    bind_contracts();
    puts("PASS: tinted art, flat cover, latch, theme list, hook binding");
    look_contracts();
    font_contracts();
    bundled_contracts();
    waiting_contracts();
    page_contracts();
    choices_contracts();
    puts("PASS: look fallback, waiting switch and unload");
    schedule_contracts();
    dark_mode_contracts();
    puts("PASS: schedule, Dark Mode");
    covers_contracts();
    puts("PASS: Menu Covers");
    layout_contracts();
    puts("PASS: Menu Layout");
    bar_shape_contracts();
    bar_pixel_contracts();
    row_contracts();
    picture_clip_contracts();
    bar_choice_contracts();
    cover_corners_contracts();
    parts_contracts();
    puts("PASS: Selection Bar");
    return 0;
}
