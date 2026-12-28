/* SPDX-License-Identifier: GPL-3.0-only */

/* Settings > Theme: a list of Classic and the themes in /Reprise/Themes/,
 * scanned when the screen opens into a block sized by a count of the folder
 * and freed after it closed. More than THEMES entries end in a row saying so. */

#include "theme_picker.h"
#include "ext.h"
#include "look.h"
#include "parts.h"
#include "rv_libc.h"
#include <stddef.h>

#define THEMES 64

static struct theme_entry *entries; /* the scanned themes while the screen is open */
static uint32_t count;              /* themes in the list */
static int overflow;              /* the folder held more themes than the list shows */
static struct rv_timer *dropping; /* the closed screen's list waits to go */
static int scanned;               /* the folder was read since the screen opened */
static rv_text_id problem;        /* why there is no list; 0 for none */
/* The overflow row names the count in its text, so the picker links no formatter. */
_Static_assert(THEMES == 64, "showing_themes names the count");

/* The active theme stays listed when the sorted list is full: in order, in
 * place of the last entry when it sorts after every other. */
static void insert_active(uint32_t capacity)
{
    const struct look *active = look_active();
    uint32_t at = 0;
    while (at < count && memcmp(entries[at].id, active->id, RVT_ID_BYTES) < 0)
        at++;
    if (at < count && !memcmp(entries[at].id, active->id, RVT_ID_BYTES))
        return;
    if (count == capacity) {
        if (at == count)
            at--;
        else
            memmove(entries + at + 1, entries + at, (count - 1 - at) * sizeof *entries);
    } else {
        memmove(entries + at + 1, entries + at, (count - at) * sizeof *entries);
        count++;
    }
    memcpy(entries[at].id, active->id, RVT_ID_BYTES);
    memcpy(entries[at].name, active->name, RVT_NAME_BYTES);
}

/* The list is scanned the first time the screen asks for it, which is while
 * it is built, before `opened`. */
static void scan(void)
{
    if (scanned)
        return;
    scanned = 1;
    if (!folder_has_files(THEME_FOLDER))
        return;
    const struct themed_service *themed = part_borrow(THEMED_MODULE);
    if (!themed) {
        problem = part_failure();
        return;
    }
    uint32_t capacity = themed->theme_count();
    if (!capacity)
        return;
    if (capacity > THEMES)
        capacity = THEMES;
    entries = rv_alloc(self, capacity * sizeof *entries);
    if (!entries) {
        problem = RV_TEXT(problem, not_enough_memory);
        return;
    }
    count = themed->theme_scan(entries, capacity, &overflow);
    if (overflow && count && look_active()->id[0])
        insert_active(capacity);
}

static void drop(void *arg)
{
    (void)arg;
    dropping = NULL;
    if (entries)
        rv_free(self, entries);
    entries = NULL;
    problem = 0;
    count = overflow = scanned = 0;
}

static const char *trouble(void)
{
    return problem ? rv_text(self, problem) : look_problem(PANE_THEME);
}

void theme_picker_opened(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_cancel(self, &dropping);
}

/* A closed screen reads its rows once more as it slides out. */
void theme_picker_closed(const struct rv_context *ctx)
{
    enum { LIST_KEPT_MS = 2000 };

    (void)ctx;
    if (!dropping)
        dropping = rv_timer_start(self, LIST_KEPT_MS, 0, drop, NULL);
    if (!dropping)
        drop(NULL);
}

uint32_t theme_picker_rows(const struct rv_context *ctx)
{
    (void)ctx;
    scan();
    return 1 + count + (overflow || trouble());
}

const char *theme_picker_row(const struct rv_context *ctx, uint32_t index,
                             const char **detail)
{
    (void)ctx;
    *detail = NULL;
    if (index == 0)
        return rv_text(self, RV_TEXT(classic));
    if (index <= count)
        return entries[index - 1].name;
    return trouble() ? trouble() : rv_text(self, RV_TEXT(showing_themes));
}

int theme_picker_select(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index > count)
        return 0;
    look_select(index ? entries[index - 1].id : "");
    look_follow(FOLLOW_LOOK);
    return 0;
}

uint32_t theme_picker_initial(const struct rv_context *ctx)
{
    (void)ctx;
    const struct look *active = look_active();
    for (uint32_t i = 0; i < count; i++)
        if (!memcmp(entries[i].id, active->id, RVT_ID_BYTES))
            return i + 1;
    return 0;
}
