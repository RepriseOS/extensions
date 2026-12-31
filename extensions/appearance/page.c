/* SPDX-License-Identifier: GPL-3.0-only */

#include "page.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_system.h"
#include "rv_ui.h"
#include <stddef.h>

/* The core puts the bar in the second line's place on its next tick, every 250 ms. */
enum { PAGE_LATE_MS = 400, PAGE_SLIDE_MS = 450, PAGE_BAR_MS = 300 };

/* A page with a bar from the start, and one with a second line until its bar begins. */
static const char WITH_BAR[] = "applying-steps", WITH_LINE[] = "applying";

static enum { PAGE_CLOSED, PAGE_LATE, PAGE_OPEN } page_state;
static enum look_pane page_pane;
static const char *page_screen;
static uint32_t settles_at; /* the page has slid in and shows its bar */
static uint32_t bar_begun, bar_percent;
static struct rv_timer *late_timer, *sliding;
static void (*waiter)(void);

const char *page_message(const struct rv_context *ctx)
{
    (void)ctx;
    static const rv_text_id texts[] = {
        [PANE_THEME] = RV_TEXT(applying, theme),
        [PANE_DARK] = RV_TEXT(applying, dark_mode),
        [PANE_ACCENT] = RV_TEXT(applying, accent),
        [PANE_FONT] = RV_TEXT(applying, font),
    };
    return rv_text(self, texts[page_pane]);
}

void page_bar(const struct rv_context *ctx, uint32_t *value, uint32_t *maximum)
{
    (void)ctx;
    *value = bar_percent;
    *maximum = bar_begun || page_screen == WITH_BAR ? 100 : 0;
}

static void settles_in(uint32_t ms)
{
    settles_at = rv_clock_us() + 1000 * ms;
}

void page_progress(uint32_t percent)
{
    if (!bar_begun && page_state == PAGE_OPEN && page_screen == WITH_LINE)
        settles_in(PAGE_BAR_MS);
    bar_begun = 1;
    if (percent > bar_percent)
        bar_percent = percent;
}

static void page_for(enum look_pane at, const char *screen)
{
    page_pane = at;
    page_screen = screen;
    bar_begun = bar_percent = 0;
}

static void push(void *arg)
{
    (void)arg;
    if (page_state != PAGE_OPEN)
        return;
    settles_in(PAGE_SLIDE_MS);
    if (rv_ui_push(self, page_screen, NULL) != RV_OK)
        page_state = PAGE_CLOSED;
}

void page_open(enum look_pane at)
{
    rv_timer_cancel(self, &late_timer);
    page_for(at, WITH_BAR);
    page_state = PAGE_OPEN;
    settles_in(PAGE_SLIDE_MS);
    if (rv_ui_post(self, push, NULL) != RV_OK)
        page_state = PAGE_CLOSED;
}

static void late_over(void *arg)
{
    late_timer = NULL;
    page_state = PAGE_OPEN;
    push(arg);
}

void page_open_late(enum look_pane at)
{
    page_for(at, WITH_LINE);
    late_timer = rv_timer_start(self, PAGE_LATE_MS, 0, late_over, NULL);
    page_state = late_timer ? PAGE_LATE : PAGE_CLOSED;
}

static void slid(void *arg)
{
    void (*then)(void) = waiter;
    (void)arg;
    sliding = NULL;
    then();
}

void page_ready(void (*then)(void))
{
    if (page_state == PAGE_LATE) {
        rv_timer_cancel(self, &late_timer);
        page_state = PAGE_CLOSED;
    }
    if (page_state == PAGE_OPEN) {
        int32_t left = (int32_t)(settles_at - rv_clock_us());
        waiter = then;
        if (left > 0 &&
            (sliding = rv_timer_start(self, (uint32_t)left / 1000 + 1, 0, slid, NULL)))
            return;
    }
    then();
}

int page_is_open(void)
{
    return page_state == PAGE_OPEN;
}

void page_close(void)
{
    rv_timer_cancel(self, &late_timer);
    if (page_state == PAGE_OPEN)
        rv_ui_close(self, page_screen);
    page_state = PAGE_CLOSED;
}

void page_unload(void)
{
    rv_timer_cancel(self, &sliding);
    page_close();
}
