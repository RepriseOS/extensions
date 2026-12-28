/* SPDX-License-Identifier: GPL-3.0-only */

#include "page.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_ui.h"
#include <stddef.h>

enum { PAGE_LATE_MS = 400, PAGE_SLIDE_MS = 450 };

static enum { PAGE_CLOSED, PAGE_LATE, PAGE_OPEN } page_state;
static enum look_pane page_pane;
static uint32_t opened_at;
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

static void push(void *arg)
{
    (void)arg;
    if (page_state != PAGE_OPEN)
        return;
    opened_at = Clock_GetMicroseconds();
    if (rv_ui_push(self, "applying", NULL) != RV_OK)
        page_state = PAGE_CLOSED;
}

void page_open(enum look_pane at)
{
    rv_timer_cancel(self, &late_timer);
    page_pane = at;
    page_state = PAGE_OPEN;
    opened_at = Clock_GetMicroseconds();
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
    page_pane = at;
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
        uint32_t shown = (Clock_GetMicroseconds() - opened_at) / 1000;
        waiter = then;
        if (shown < PAGE_SLIDE_MS &&
            (sliding = rv_timer_start(self, PAGE_SLIDE_MS - shown, 0, slid, NULL)))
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
        rv_ui_close(self, "applying");
    page_state = PAGE_CLOSED;
}

void page_unload(void)
{
    rv_timer_cancel(self, &sliding);
    page_close();
}
