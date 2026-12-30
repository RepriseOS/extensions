/* SPDX-License-Identifier: GPL-3.0-only */

/* Developer Tools: Settings > Developer, with a page for each tool. */

#include "rv_api.h"
#include "rv_libc.h"
#include "rv_menus.h"
#include "rv_ui.h"
#include "tools.h"

rv_extension_handle self;

static void apply(uint32_t module, uint16_t switch_key, int booting)
{
    const struct tool_service *tool = rv_module_service(self, module);
    if (!tool) {
        if (!rv_setting_get_int(self, switch_key))
            return;
        if (rv_module_load(self, module) != RV_OK) {
            rv_log("developer-tools: a tool did not load");
            /* A switch the user just turned on goes back to off. */
            if (!booting)
                rv_setting_set_int(self, switch_key, 0);
            return;
        }
        tool = rv_module_service(self, module);
    }
    tool->changed(booting);
}

static void setting_changed(uint16_t key)
{
    static uint8_t started;
    int booting = !started, all = key == RV_SETTING_KEY_ALL;
    started = 1;
    if (all || key == KEY_DEBUGGING || key == KEY_DISK_MODE)
        apply(MODULE_USB, KEY_DEBUGGING, booting);
    if (all || key == KEY_OVERLAY || key == KEY_PERFORMANCE || key == KEY_MEMORY ||
        key == KEY_AUDIO || key == KEY_FRAME_TIME)
        apply(MODULE_OVERLAY, KEY_OVERLAY, booting);
}

static const rv_text_id delays[] = {RV_TEXT_STOCK(off), RV_TEXT(seconds5),
                                    RV_TEXT(seconds10), RV_TEXT(seconds30)};
static const rv_text_id durations[] = {RV_TEXT(seconds15), RV_TEXT(seconds30),
                                       RV_TEXT(minutes1), RV_TEXT(minutes2),
                                       RV_TEXT(minutes5)};
static const rv_text_id sources[] = {RV_TEXT(both), RV_TEXT(cpu), RV_TEXT(sound)};
static const rv_text_id locations[] = {RV_TEXT(memory), RV_TEXT(disk)};

static const struct rv_setting settings[] = {
    RV_SETTING_BOOL(KEY_DEBUGGING, RV_TEXT(debugging), 0),
    RV_SETTING_BOOL(KEY_DISK_MODE, RV_TEXT(disk_mode), 0),
    RV_SETTING_BOOL(KEY_OVERLAY, RV_TEXT(show_overlay), 0),
    RV_SETTING_BOOL(KEY_PERFORMANCE, RV_TEXT(performance), 1),
    RV_SETTING_BOOL(KEY_MEMORY, RV_TEXT(memory), 1),
    RV_SETTING_BOOL(KEY_AUDIO, RV_TEXT(audio), 0),
    RV_SETTING_BOOL(KEY_FRAME_TIME, RV_TEXT(frame_time), 0),
    RV_SETTING_LABELLED(KEY_DELAY, RV_TEXT(delay), 1, delays),
    RV_SETTING_LABELLED(KEY_DURATION, RV_TEXT(duration), 2, durations),
    RV_SETTING_LABELLED(KEY_DATA, RV_TEXT(data), BOTH, sources),
    RV_SETTING_LABELLED(KEY_LOCATION, RV_TEXT(location), 0, locations),
    RV_SETTING_BOOL(KEY_COUNTDOWN, RV_TEXT(countdown), 1),
};

static const char *debugging_caption(const struct rv_context *ctx)
{
    (void)ctx;
    return rv_text(self, rv_setting_get_int(self, KEY_DEBUGGING)
                             ? RV_TEXT(caption, answers_debug_requests)
                             : RV_TEXT(caption, ignores_debug_requests));
}

static const char *disk_mode_caption(const struct rv_context *ctx)
{
    (void)ctx;
    return rv_text(self, rv_setting_get_int(self, KEY_DISK_MODE)
                             ? RV_TEXT(caption, enters_disk_mode_on_usb)
                             : RV_TEXT(caption, never_enters_disk_mode));
}

static const char *usb_caption(const struct rv_context *ctx)
{
    (void)ctx;
    if (!rv_setting_get_int(self, KEY_DEBUGGING))
        return rv_text(self, RV_TEXT_STOCK(off));
    return rv_text(self, rv_setting_get_int(self, KEY_DISK_MODE)
                             ? RV_TEXT(caption, debugging_with_disk_mode)
                             : RV_TEXT(caption, debugging_without_disk_mode));
}

static void start_recording(const struct rv_context *ctx)
{
    (void)ctx;
    if (rv_module_load(self, MODULE_OVERLAY) == RV_OK) {
        const struct tool_service *tool = rv_module_service(self, MODULE_OVERLAY);
        static const uint16_t wait[] = {0, 5, 10, 30};
        static const uint16_t length[] = {15, 30, 60, 120, 300};
        const struct record_options options = {
            .delay = wait[rv_setting_get_int(self, KEY_DELAY)],
            .duration = length[rv_setting_get_int(self, KEY_DURATION)],
            .data = rv_setting_get_int(self, KEY_DATA),
            .disk = rv_setting_get_int(self, KEY_LOCATION),
            .countdown = rv_setting_get_int(self, KEY_COUNTDOWN),
        };
        tool->record(&options);
        rv_ui_refresh(self, NULL);
    }
}

static const char *record_caption(const struct rv_context *ctx)
{
    (void)ctx;
    static char text[48];
    const struct tool_service *tool = rv_module_service(self, MODULE_OVERLAY);
    if (!tool || !tool->capture->state)
        return rv_text(self, RV_TEXT(caption, record));
    const volatile struct capture *c = tool->capture;
    if (c->state == CAP_WAIT)
        return rv_text(self, RV_TEXT(caption, waiting));
    if (c->state != CAP_DONE)
        return rv_text(self, RV_TEXT(caption, recording));
    if (!c->samples)
        return rv_text(self, RV_TEXT(caption, no_samples));
    if (*tool->save_status == SAVE_FAILED)
        return rv_text(self, RV_TEXT(caption, failed));
    if (*tool->save_status == SAVED)
        return rv_text(self, RV_TEXT(caption, saved));
    if (c->boosted == UINT32_MAX)
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, audio_result)),
                  c->drops);
    else if (c->drops == UINT32_MAX)
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, cpu_result)),
                  c->levels[0] * 100 / c->samples);
    else
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, results)),
                  c->levels[0] * 100 / c->samples, c->drops);
    return text;
}

static const struct rv_row tool_rows[] = {
    RV_ROW_PUSH(RV_TEXT(overlay), "overlay", .id = "overlay"),
    RV_ROW_PUSH(RV_TEXT(usb_debugging), "usb-debugging", .id = "usb-debugging"),
    RV_ROW_PUSH(RV_TEXT(record), "record", .id = "record"),
};

static const struct rv_pane tool_panes[] = {
    {.caption_setting = KEY_OVERLAY, .bitmap = RV_BITMAP("settings-overlay")},
    {.caption_text = usb_caption, .bitmap = RV_BITMAP("usb-debugging")},
    {.caption_text = record_caption, .bitmap = RV_BITMAP("record")},
};

static const volatile struct capture *result(void)
{
    const struct tool_service *tool = rv_module_service(self, MODULE_OVERLAY);
    return tool ? tool->capture : NULL;
}

static const char *start_label(const struct rv_context *ctx)
{
    (void)ctx;
    const volatile struct capture *c = result();
    return rv_text(self, c && c->state == CAP_WAIT      ? RV_TEXT(cancel)
                         : c && c->state == CAP_RUNNING ? RV_TEXT(stop)
                                                        : RV_TEXT(start));
}

static const char *location_caption(const struct rv_context *ctx)
{
    (void)ctx;
    return rv_text(self, rv_setting_get_int(self, KEY_LOCATION)
                             ? RV_TEXT(caption, disk)
                             : RV_TEXT(caption, memory));
}

static const char *data_caption(const struct rv_context *ctx)
{
    (void)ctx;
    static const rv_text_id captions[] = {RV_TEXT(caption, data), RV_TEXT(caption, cpu),
                                          RV_TEXT(caption, sound)};
    return rv_text(self, captions[rv_setting_get_int(self, KEY_DATA)]);
}

enum { START, DURATION, DELAY, DATA, LOCATION, COUNTDOWN, LAST };
static const struct rv_row record_rows[] = {
    RV_ROW_ACTION(RV_TEXT(start), start_recording, .text = start_label, .id = "start"),
    RV_ROW_SETTING(RV_TEXT(duration), KEY_DURATION, .id = "duration"),
    RV_ROW_SETTING(RV_TEXT(delay), KEY_DELAY, .id = "delay"),
    RV_ROW_SETTING(RV_TEXT(data), KEY_DATA, .id = "metrics"),
    RV_ROW_SETTING(RV_TEXT(location), KEY_LOCATION, .id = "location"),
    RV_ROW_SETTING(RV_TEXT(countdown), KEY_COUNTDOWN, .id = "timer"),
    RV_ROW_PUSH(RV_TEXT(caption, last), "results", .id = "results"),
};
static const struct rv_pane record_panes[] = {
    {.caption_text = record_caption, .bitmap = RV_BITMAP("record")},
    {.caption = RV_TEXT(caption, duration), .bitmap = RV_BITMAP("record")},
    {.caption = RV_TEXT(caption, delay), .bitmap = RV_BITMAP("record")},
    {.caption_text = data_caption, .bitmap = RV_BITMAP("record")},
    {.caption_text = location_caption, .bitmap = RV_BITMAP("record")},
    {.caption = RV_TEXT(caption, countdown), .bitmap = RV_BITMAP("record")},
    {.caption_text = record_caption, .bitmap = RV_BITMAP("record")},
};

static int record_available(const struct rv_context *ctx, uint32_t row)
{
    (void)ctx;
    const volatile struct capture *c = result();
    if (row == LAST)
        return c && c->state == CAP_DONE && c->samples;
    return row == START || !c || c->state == CAP_IDLE || c->state == CAP_DONE;
}

static const char *result_value(rv_text_id label, uint32_t value)
{
    static char line[40];
    rv_format(line, sizeof line, rv_text(self, label), value);
    return line;
}

static const char *fastest_text(const struct rv_context *ctx)
{
    (void)ctx;
    const volatile struct capture *c = result();
    return result_value(RV_TEXT(caption, fastest), c->levels[0] * 100 / c->samples);
}

static const char *boost_text(const struct rv_context *ctx)
{
    (void)ctx;
    const volatile struct capture *c = result();
    return result_value(RV_TEXT(caption, boost), c->boosted * 100 / c->samples);
}

static const char *minimum_text(const struct rv_context *ctx)
{
    (void)ctx;
    uint32_t minimum = result()->minimum;
    return minimum <= 100 ? result_value(RV_TEXT(caption, minimum), minimum)
                          : rv_text(self, RV_TEXT(caption, unavailable));
}

static const char *drops_text(const struct rv_context *ctx)
{
    (void)ctx;
    return result_value(RV_TEXT(caption, drops), result()->drops);
}

static const struct rv_row result_rows[] = {
    RV_ROW_INFO(RV_TEXT(cpu), fastest_text),
    RV_ROW_INFO(RV_TEXT(cpu), boost_text),
    RV_ROW_INFO(RV_TEXT(sound), minimum_text),
    RV_ROW_INFO(RV_TEXT(sound), drops_text),
};

static int result_available(const struct rv_context *ctx, uint32_t row)
{
    (void)ctx;
    const volatile struct capture *c = result();
    return c && c->samples && (row < 2 ? c->boosted : c->drops) != UINT32_MAX;
}

static const struct rv_row overlay_rows[] = {
    RV_ROW_SETTING(RV_TEXT(show_overlay), KEY_OVERLAY, .id = "show-overlay"),
    RV_ROW_SETTING(RV_TEXT(performance), KEY_PERFORMANCE, .id = "performance"),
    RV_ROW_SETTING(RV_TEXT(memory), KEY_MEMORY, .id = "memory"),
    RV_ROW_SETTING(RV_TEXT(audio), KEY_AUDIO, .id = "audio"),
    RV_ROW_SETTING(RV_TEXT(frame_time), KEY_FRAME_TIME, .id = "frame-time"),
};

static const struct rv_pane overlay_panes[] = {
    {.caption = RV_TEXT(caption, at_the_bottom),
     .bitmap = RV_BITMAP("settings-overlay")},
    {.caption = RV_TEXT(caption, pictures_and_processor),
     .bitmap = RV_BITMAP("settings-overlay")},
    {.caption = RV_TEXT(caption, free_and_used),
     .bitmap = RV_BITMAP("settings-overlay")},
    {.caption = RV_TEXT(caption, buffer), .bitmap = RV_BITMAP("settings-overlay")},
    {.caption = RV_TEXT(caption, frame_time), .bitmap = RV_BITMAP("settings-overlay")},
};

enum { ROW_DEBUGGING, ROW_DISK_MODE };

static const struct rv_row usb_rows[] = {
    [ROW_DEBUGGING] =
        RV_ROW_SETTING(RV_TEXT(debugging), KEY_DEBUGGING, .id = "debugging"),
    [ROW_DISK_MODE] =
        RV_ROW_SETTING(RV_TEXT(disk_mode), KEY_DISK_MODE, .id = "disk-mode"),
};

static const struct rv_pane usb_panes[] = {
    [ROW_DEBUGGING] = {.caption_text = debugging_caption,
                       .bitmap = RV_BITMAP("usb-debugging")},
    [ROW_DISK_MODE] = {.caption_text = disk_mode_caption,
                       .bitmap = RV_BITMAP("usb-debugging")},
};

/* Disk Mode matters only while Debugging keeps the computer out. */
static int usb_row_available(const struct rv_context *ctx, uint32_t row)
{
    (void)ctx;
    return row != ROW_DISK_MODE || rv_setting_get_int(self, KEY_DEBUGGING);
}

static const struct rv_screen screens[] = {
    RV_SCREEN_LIST_PANES("record", RV_TEXT(record), record_rows, record_panes,
                         .list.available = record_available),
    RV_SCREEN_LIST("results", RV_TEXT(caption, last), result_rows,
                   .list.available = result_available),
    RV_SCREEN_LIST_PANES("developer", RV_TEXT(developer), tool_rows, tool_panes),
    RV_SCREEN_LIST_PANES("overlay", RV_TEXT(overlay), overlay_rows, overlay_panes),
    RV_SCREEN_LIST_PANES("usb-debugging", RV_TEXT(usb_debugging), usb_rows, usb_panes,
                         .list.available = usb_row_available),
};

static const struct rv_menu_entry entries[] = {
    RV_MENU_ENTRY(RV_MENU_SETTINGS, RV_SETTINGS_LEGAL,
                  RV_ROW_PUSH(RV_TEXT(developer), "developer"),
                  .pane = RV_PANE(.caption = RV_TEXT(caption, tools_for_developers),
                                  .bitmap = RV_BITMAP("settings-developer"))),
};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_SETTINGS(settings),
    RV_SCREENS(screens),
    RV_ENTRIES(entries),
    .setting_changed = setting_changed,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
