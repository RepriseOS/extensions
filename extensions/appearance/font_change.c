/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_change.h"
#include "ext.h"
#include "fonts.h"
#include "osos-2.0.5.h"
#include "page.h"
#include "parts.h"
#include <stddef.h>

/* Steps run for SLICE_US, then the screen has its turn. The spinner moves every 250 ms.
 * A glyph pass or disk mode is looked for again after WAIT_MS. */
enum { SLICE_US = 60 * 1000, TURN_MS = 5, WAIT_MS = 100 };

/* Characters the new font lacks come from Helvetica's file, seconds after the last other
 * read. A hard disk is asleep again by then, so a read this often keeps it running. */
enum { DISK_MS = 1000 };

static const struct switch_service *(*load_switcher)(void);
static void (*finished)(int loaded, int drawn);
static const struct switch_service *switcher;
static struct rv_timer *next, *disk;
static int running;
static int file; /* the next to read */

int font_change_runs(void)
{
    return running;
}

static const struct fonts_service *fonts_part(void)
{
    return part(FONTS_MODULE, 0);
}

static void disk_keep(void *arg)
{
    (void)arg;
    disk_wake(NULL);
}

static void end(int loaded, int drawn)
{
    const struct fonts_service *fonts = fonts_part();
    if (fonts)
        fonts->release();
    rv_timer_cancel(self, &disk);
    running = 0;
    switcher = NULL;
    finished(loaded, drawn);
}

/* The part of the page's bar for each font file, in percent. The steps have the rest. */
enum { FILE_PERCENT = 5, FILES_PERCENT = FONT_COUNT * FILE_PERCENT };

static void steps(void *arg);
static void begin(void);

/* The font files into memory, one after the other, while the page slides in and the disk
 * runs; then the change. */
static void files(void)
{
    const struct fonts_service *fonts = fonts_part();
    page_progress((uint32_t)file * FILE_PERCENT);
    while (fonts && file < FONT_COUNT && disk_ours())
        if (fonts->hold(fonts_wanted(), file++, files))
            return;
    page_ready(begin);
}

/* The next slice after `ms`, or without memory for the timer at the next turn of the
 * message loop. */
static int later(uint32_t ms)
{
    next = rv_timer_start(self, ms, 0, steps, NULL);
    return next || rv_ui_post(self, steps, NULL) == RV_OK;
}

static void steps(void *arg)
{
    uint32_t from = Clock_GetMicroseconds();
    (void)arg;
    next = NULL;
    if (!switcher)
        return;
    for (;;) {
        if (!fonts_settled()) {
            if (!later(WAIT_MS))
                end(1, 0);
            return;
        }
        int result = switcher->fonts_step();
        if (result < FONTS_MORE) {
            end(1, result == FONTS_DONE);
            return;
        }
        page_progress(FILES_PERCENT +
                      (100 - FILES_PERCENT) * switcher->fonts_percent() / 100);
        if (Clock_GetMicroseconds() - from >= SLICE_US) {
            if (later(TURN_MS))
                return;
            from = Clock_GetMicroseconds();
        }
    }
}

static void begin(void)
{
    if (!(switcher = load_switcher())) {
        end(0, 0);
        return;
    }
    switcher->fonts_begin(fonts_wanted());
    steps(NULL);
}

static void disk_runs(void)
{
    if (!running)
        return;
    disk = rv_timer_start(self, DISK_MS, 1, disk_keep, NULL);
    file = 0;
    /* Loads the fonts module. Without the memory `begin` says so. */
    if (!fonts_ready(fonts_wanted()))
        file = FONT_COUNT;
    files();
}

void font_change_start(const struct switch_service *(*load)(void),
                       void (*done)(int loaded, int drawn))
{
    running = 1;
    load_switcher = load;
    finished = done;
    if (!disk_wake(disk_runs))
        disk_runs();
}

int font_change_stop(void)
{
    int ran = running;
    const struct fonts_service *fonts = fonts_part();
    rv_timer_cancel(self, &next);
    rv_timer_cancel(self, &disk);
    if (fonts)
        fonts->release();
    running = 0;
    switcher = NULL;
    return ran;
}
