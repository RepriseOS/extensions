/* SPDX-License-Identifier: GPL-3.0-only */
#include "progress.h"
#include "../shared/fill_text.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_ui.h"

static rv_extension_handle sync_self;
static volatile uint32_t parsed, total;
static volatile int artwork;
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

static void set_progress(int count, int maximum, int is_artwork)
{
    uint32_t irq = rv_irq_save();
    parsed = count;
    total = maximum;
    artwork = is_artwork;
    rv_irq_restore(irq);
}

static void set_status(const char *text)
{
    uint32_t irq = rv_irq_save();
    if (artwork) {
        artwork = 0;
        parsed = total;
    }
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
    int is_artwork = artwork;
    memcpy(line, status, sizeof line);
    rv_irq_restore(irq);
    if (is_artwork)
        count_text(line, sizeof line, rv_text(sync_self, RV_TEXT(progress, artwork)), count, maximum);
    else if (maximum && count < maximum)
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

static const struct sync_progress service = {set_status, set_progress};

static int wanted(enum rv_library_load reason)
{
    (void)reason;
    set_progress(0, 0, 0);
    set_status("");
    return 1;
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
