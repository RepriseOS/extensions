/* SPDX-License-Identifier: GPL-3.0-only */

/* The progress page over the screens while a look or a font changes. */

#ifndef PAGE_H
#define PAGE_H
#include "look.h"
#include "rv_api.h"

/* The page for a font change from `pane`, at once and with a bar. The screen a row was
 * chosen on may close first. */
void page_open(enum look_pane pane);
/* The page if the change still waits for the disk after a moment. Its second line says
 * so. */
void page_open_late(enum look_pane pane);
/* Calls `then` when work may hold the screen: once the page has slid in and shows a bar
 * that has begun, or right away without a page. A page that was to come late does not come any more. */
void page_ready(void (*then)(void));
/* The bar is at `percent` and never goes back. The first call puts it in the place of
 * the second line. */
void page_progress(uint32_t percent);
void page_close(void);
int page_is_open(void);
/* Before the extension unloads. */
void page_unload(void);

const char *page_message(const struct rv_context *ctx);
void page_bar(const struct rv_context *ctx, uint32_t *value, uint32_t *maximum);

#endif
