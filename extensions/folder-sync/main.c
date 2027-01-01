/* SPDX-License-Identifier: GPL-3.0-only */
#include "engine/service.h"
#include "../shared/fill_text.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_menus.h"
#include "rv_ui.h"

static rv_extension_handle sync_self;
static volatile uint32_t parsed, total;
static char status[96];

static struct rv_timer *timer;

static void refresh(void *arg)
{
    (void)arg;
    rv_ui_refresh(sync_self, "import");
}

static void opened(const struct rv_context *ctx)
{
    timer = rv_timer_start(ctx->self, 250, 1, refresh, NULL);
}

static void closed(const struct rv_context *ctx)
{
    rv_timer_cancel(ctx->self, &timer);
}

static void set_progress(uint32_t count, uint32_t maximum)
{
    uint32_t irq = rv_irq_save();
    parsed = count;
    total = maximum;
    rv_irq_restore(irq);
}

static void set_status(const char *text)
{
    uint32_t irq = rv_irq_save();
    parsed = total; /* the count makes room for the text */
    rv_copy_utf8(status, sizeof status, text);
    rv_irq_restore(irq);
}

static void number_text(char out[11], uint32_t value)
{
    static const uint32_t powers[] = {1000000000, 100000000, 10000000, 1000000, 100000,
                                      10000,      1000,      100,      10,      1};
    unsigned n = 0;
    for (unsigned i = 0; i < 10; i++) {
        char digit = '0';
        for (; value >= powers[i]; value -= powers[i])
            digit++;
        if (n || digit != '0' || i == 9)
            out[n++] = digit;
    }
    out[n] = 0;
}

/* `text` holds two %u, for the count and the maximum. */
static void count_text(char *line, uint32_t capacity, const char *text, uint32_t count,
                       uint32_t maximum)
{
    char first[96], number[11];
    number_text(number, count);
    fill_text(first, sizeof first, text, number);
    number_text(number, maximum);
    fill_text(line, capacity, first, number);
}

static const char *message(const struct rv_context *ctx)
{
    (void)ctx;
    static char line[96];
    uint32_t irq = rv_irq_save();
    unsigned count = parsed, maximum = total;
    memcpy(line, status, sizeof line);
    rv_irq_restore(irq);
    if (maximum && count < maximum)
        count_text(line, sizeof line, rv_text(sync_self, RV_TEXT(progress, songs)), count, maximum);
    return line;
}

static void bar(const struct rv_context *ctx, uint32_t *value, uint32_t *maximum)
{
    (void)ctx;
    uint32_t irq = rv_irq_save();
    *value = parsed;
    *maximum = total;
    rv_irq_restore(irq);
}

/* What the import depends on besides the folders. */
enum { RULES = 2 };
static struct folders_watch watch = {.unknown = 1};
static struct folders folders;
static enum folders_state state;

static const struct sync_service service = {set_status, set_progress, &watch, &folders, &state, RULES};

/* Runs before each disk command of a computer, on the USB task. */
static uint32_t on_command(void *msc, const uint8_t *cbw, const void *next)
{
    folders_command(&watch, cbw);
    return rv_hook_next(next, (uint32_t)msc, (uint32_t)cbw, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_USBMSC_ProcessCommandBlockWrapper_call, on_command),
};

static int wanted(enum rv_library_load reason)
{
    int all = reason == RV_LIBRARY_LOAD_RELOAD;
    set_progress(0, 0);
    set_status("");
    folders_free(sync_self, &folders);
    /* A manual sync also checks library records when the folders match. */
    state = folders_check(sync_self, &watch, RULES, all, &folders);
    return state != FOLDERS_SAME || all;
}

static void manual(const struct rv_context *ctx) { rv_media_library_reload(ctx->self); }

static const struct rv_screen screens[] = {
    /* The import keeps the iPod awake. The backlight follows its setting. */
    RV_SCREEN_PROGRESS("import", RV_TEXT_MANIFEST_NAME, 0, 0, bar, .progress.message_text = message,
                       .progress.keep_awake = RV_KEEP_AWAKE_BACKLIGHT_SETTING,
                       .opened = opened, .closed = closed),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_ABOUT,
                  RV_ROW_ACTION(RV_TEXT_MANIFEST_NAME, manual),
                  .pane = RV_PANE(.caption = RV_TEXT_MANIFEST_DESCRIPTION,
                                  .bitmap = RV_BITMAP("settings-folder-sync"))),
};

static const struct rv_setting settings[] = {
    RV_SETTING_LOGGING(1),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
    .service = &service,
    .hooks = hooks,
    .hook_count = 1,
};

static const struct rv_library_step step = {
    .size = sizeof step,
    .module = 1,
    .screen = "import",
    .wanted = wanted,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    sync_self = handle;
    if (rv_media_library_step(handle, &step) != RV_OK)
        return NULL;
    return &extension;
}
