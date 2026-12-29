/* SPDX-License-Identifier: GPL-3.0-only */

#include "look.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "choices.h"
#include "cover_corners.h"
#include "dark_mode.h"
#include "font_change.h"
#include "fonts.h"
#include "glass_views.h"
#include "latch.h"
#include "list_rows.h"
#include "menu_layout.h"
#include "page.h"
#include "parts.h"
#include "rv_libc.h"
#include "style.h"
#include "theme.h"
#include <stddef.h>

struct look_state look_state;
static int switcher_loaded; /* the switch module is held until finish releases it */
static int busy;            /* a switch is writing settings */
static int theming_off;     /* a restore failed: no theming until the next boot */
static rv_text_id problem;  /* what the last switch could not do; 0 for nothing */
static enum look_pane problem_at; /* the pane that shows it */
static rv_text_id font_problem;   /* why the last font change failed, for its pane; 0 */
static int
    standing_in;     /* Classic is on screen for a stored theme whose file is missing */
static int stood_in; /* it was before the switch that runs */

/* What the pages extensions draw look like: the colours and the bar. */
static struct rv_look pages = {.size = sizeof pages};

const struct look *look_active(void)
{
    return &look_state.active;
}

/* Whether the look has the other appearance to switch to. */
static int look_dark_available(void)
{
    return !look_state.active.id[0] || look_state.active.appearances ==
                                           (RVT_APPEARANCE_LIGHT | RVT_APPEARANCE_DARK);
}

const char *look_appearance_note(void)
{
    if (look_dark_available())
        return NULL;
    return rv_text(self, look_state.active.appearances == RVT_APPEARANCE_DARK
                             ? RV_TEXT(dark_mode, theme_only_dark)
                             : RV_TEXT(dark_mode, theme_only_light));
}

const char *look_problem(enum look_pane pane)
{
    if (pane == PANE_FONT)
        return font_problem ? rv_text(self, font_problem) : NULL;
    return problem && problem_at == pane ? rv_text(self, problem) : NULL;
}

int look_busy(void)
{
    return busy;
}

int look_theming_off(void)
{
    return theming_off;
}

void look_volume_changed(void)
{
    const struct themed_service *themed = themed_part();
    look_state.stock_checked = 0;
    if (themed)
        themed->volume_changed();
}

/* Classic with a square bar is no look, so another theme can set one. */
static int hand_over(void)
{
    return rv_ui_look_set(self, pages.colors || pages.radius ? &pages : NULL);
}

void look_colors_set(const rv_color *roles)
{
    pages.colors = roles;
    hand_over();
}

int look_bar_set(uint8_t radius, uint8_t margin)
{
    pages.radius = radius;
    pages.margin = margin;
    int result = hand_over();
    if (result != RV_OK)
        pages.radius = 0;
    return result;
}

static uint32_t theme_setting(char id[RVT_ID_BYTES])
{
    memset(id, 0, RVT_ID_BYTES);
    return rv_setting_read(self, KEY_THEME, id, RVT_ID_BYTES - 1);
}

/* The choices from before a switch that waited: presses while it waits are not
 * the old theme's. NULL without one. */
static const struct choices *before;
/* After a failed switch the setting keeps an accent the screen does not show: the
 * theme's own, unless the listener was changing it. */
static int accent_differs;
/* An accent change that waits for the disk. */
static int accent_waits;
static unsigned accent_next;

/* Stores the theme on the screen; the settings take its choices. 1 when it is
 * another one. */
static int theme_write_back(void)
{
    char id[RVT_ID_BYTES];
    struct choices now;
    theme_setting(id);
    if (standing_in || !memcmp(id, look_state.active.id, RVT_ID_BYTES))
        return 0;
    if (!before)
        choices_read(&now);
    busy = 1;
    rv_setting_write(self, KEY_THEME, RV_SETTING_TYPE_STRING, look_state.active.id,
                     (uint32_t)strlen(look_state.active.id));
    choices_swap(id, before ? before : &now, look_state.active.id);
    busy = 0;
    return 1;
}

/* Writes the settings to say what is on the screen; `asked` is the appearance
 * the action wanted. Auto stays while the screen shows what it asked for. */
static void settings_write_back(int asked)
{
    theme_write_back();
    int32_t stored = rv_setting_int_get(self, KEY_DARK);
    busy = 1;
    if ((stored == DARK_AUTO ? asked : stored == DARK_ON) != look_state.active.dark)
        rv_setting_int_set(self, KEY_DARK, look_state.active.dark ? DARK_ON : DARK_OFF);
    if (!accent_differs &&
        (unsigned)rv_setting_int_get(self, KEY_ACCENT) != look_state.active.accent)
        rv_setting_int_set(self, KEY_ACCENT, (int32_t)look_state.active.accent);
    busy = 0;
}

static const struct switch_service *switcher_load(void)
{
    const struct switch_service *switcher = part_borrow(SWITCH_MODULE);
    switcher_loaded = switcher != NULL;
    return switcher;
}

static void switcher_unload(void)
{
    if (switcher_loaded)
        rv_module_unload(self, SWITCH_MODULE);
    switcher_loaded = 0;
}

/* A font change tries again after this long while it has to wait. */
#define FONT_POLL_MS 500
static struct rv_timer *font_timer;
static int paged;      /* the change that runs has the page */
static int font_paged; /* so has the font change that waits */

static void font_retry(void *arg)
{
    (void)arg;
    int page = font_paged;
    font_timer = NULL;
    font_paged = 0;
    if (page)
        look_font_chosen();
    else
        look_font();
}

static void font_later(void)
{
    if (!font_timer)
        font_timer = rv_timer_start(self, FONT_POLL_MS, font_retry, NULL);
    font_problem = font_timer ? 0 : RV_TEXT(problem, not_enough_memory);
}

/* Whether the fonts the Font setting and the look ask for are to be switched
 * to now: 0 when they are on the screen or wait for a glyph pass. */
static int font_due(void)
{
    font_problem = 0;
    if (fonts_drawn(fonts_wanted()))
        return 0;
    if (fonts_settled())
        return 1;
    font_later();
    return 0;
}

/* The switch module with the colours and the artwork it works on; NULL without the
 * memory for both. */
static const struct switch_service *look_switcher_load(void)
{
    return themed_load() ? switcher_load() : NULL;
}

/* The switch module, held or loaded here, with what those fonts need; NULL without
 * the memory. */
static const struct switch_service *font_switcher_load(void)
{
    if (!fonts_ready(fonts_wanted()))
        return NULL;
    return switcher_loaded ? rv_module_service(self, SWITCH_MODULE) : switcher_load();
}

/* Those fonts at once; the caller lets the module go. */
static void font_switch(void)
{
    const struct switch_service *switcher = font_switcher_load();
    font_problem = !switcher ? part_failure()
                   : !switcher->fonts(fonts_wanted())
                       ? RV_TEXT(problem, not_enough_memory)
                       : 0;
}

static enum follow_cause follow_after; /* for look_follow once the fonts are there */

static void font_changed(int loaded, int drawn)
{
    font_problem = !loaded  ? part_failure()
                   : !drawn ? RV_TEXT(problem, not_enough_memory)
                            : 0;
    switcher_unload();
    paged = 0;
    rv_ui_refresh(self, NULL);
    page_close();
    rv_ui_redraw(self);
    latch_finish();
    look_follow(follow_after);
    /* Another font was chosen meanwhile. */
    if (drawn && font_due())
        font_later();
}

/* Those fonts behind the page, which is open. The latch stays closed until then. */
static void font_change(void)
{
    follow_after = FOLLOW_SCHEDULE;
    font_change_start(font_switcher_load, font_changed);
}

/* After a switch or an accent change, `accent` saying which: the settings,
 * the canvas colours, the draw hooks, the cached drawings and the screens
 * follow what is there; the switch module is let go. */
static void finish(enum switch_result result, int asked, int accent,
                   enum look_pane pane)
{
    if (result != SWITCH_OK && !problem)
        problem = result == SWITCH_RESTORE_FAILED ? RV_TEXT(problem, restore_artwork)
                  : accent                        ? RV_TEXT(problem, change_accent)
                  : result == SWITCH_RECOVERED    ? RV_TEXT(problem, apply_theme)
                                                  : RV_TEXT(problem, load_theme);
    if (problem)
        problem_at = pane;
    if (result == SWITCH_RESTORE_FAILED) {
        theming_off = 1;
        busy = 1;
        rv_setting_int_set(self, KEY_AVAILABLE, 0);
        busy = 0;
    }
    /* Nothing changed: Classic still stands in for the stored theme. */
    if (result == SWITCH_LOAD_FAILED && !accent)
        standing_in |= stood_in;
    /* Before the font, which is the theme's choice. */
    int other = theme_write_back();
    if (other && result != SWITCH_OK)
        accent_differs = 1;
    if ((unsigned)rv_setting_int_get(self, KEY_ACCENT) == look_state.active.accent)
        accent_differs = 0;
    int font = (!accent || other) && font_due(), behind = font && paged;
    /* A font that waits for a glyph pass gets the page later. */
    if ((!accent || other) && !font && font_timer && paged)
        font_paged = 1;
    if (font && !behind)
        font_switch();
    if (!behind)
        switcher_unload();
    settings_write_back(asked);
    const struct themed_service *themed = themed_part();
    unsigned failed = themed ? themed->follow() : 0;
    if (failed & THEMED_ASSETS_HELD && !accent && !problem) {
        problem = RV_TEXT(problem, artwork_held);
        problem_at = PANE_THEME;
    }
    if (failed & THEMED_NO_MEMORY && !problem) {
        problem = RV_TEXT(problem, not_enough_memory);
        problem_at = pane;
    }
    rv_ui_refresh(self, "theme");
    if (behind) {
        if (!page_is_open())
            page_open(pane);
        font_change();
        return;
    }
    paged = 0;
    page_close();
    rv_ui_redraw(self);
    latch_finish();
}

/* A switch from `file`, whose header is in `header`; both NULL to open and
 * read the look's file here. */
static void switch_run(const char *id, int dark, unsigned accent, enum look_pane pane,
                       struct rv_file *file, const uint8_t *header)
{
    struct look look;
    struct section pack = {0, 0, 0};
    const struct switch_service *switcher;
    enum switch_result result = SWITCH_LOAD_FAILED;
    enum look_pane at = pane;
    int asked = dark;
    const struct themed_service *themed = themed_load();
    memset(&look, 0, sizeof look);
    if (!themed) {
        problem = part_failure();
        if (file)
            rv_file_close(self, file);
        accent_differs = pane != PANE_ACCENT;
        finish(SWITCH_LOAD_FAILED, asked, 0, at);
        return;
    }
    if (id[0]) {
        enum theme_result opened =
            header ? themed->theme_header(header, id, dark, &look, &pack)
                   : themed->theme_open(id, dark, &file, &look, &pack);
        if (opened == THEME_UNAVAILABLE) {
            /* Classic in the same appearance and accent, the stored theme kept. */
            if (header)
                rv_file_close(self, file);
            file = NULL;
            header = NULL;
            memset(&look, 0, sizeof look);
            problem = RV_TEXT(problem, theme_unavailable);
            standing_in = 1;
            id = "";
        } else {
            if (opened == THEME_NOT_IN_APPEARANCE &&
                !memcmp(look.id, look_state.active.id, RVT_ID_BYTES) &&
                look.dark == look_state.active.dark &&
                accent == look_state.active.accent) {
                /* The theme's one appearance is on the screen already: only
                 * the settings have to say so. */
                rv_file_close(self, file);
                accent_differs = 0;
                finish(SWITCH_OK, asked, 0, pane);
                return;
            }
            dark = look.dark;
        }
    }
    /* Another theme than the stored one comes with its own accent. A switch that
     * waited for its header finds the disk running for the record. */
    if (!standing_in) {
        char own[RVT_ID_BYTES];
        theme_setting(own);
        if (memcmp(own, look.id, RVT_ID_BYTES))
            accent = choices_accent(look.id);
    }
    look.dark = dark;
    look.accent = accent;
    if (!id[0] && !(header ? themed->header_place(header, &look, &pack)
                           : look_file_open(&look, &file) &&
                                 themed->pack_place(file, &look, &pack))) {
        problem =
            dark ? RV_TEXT(problem, load_dark_artwork) : RV_TEXT(problem, load_classic);
        if (dark)
            at = PANE_DARK;
    } else if (!(switcher = switcher_load())) {
        problem = part_failure();
    } else {
        themed->before();
        result = switcher->apply(file, &look, &pack);
    }
    if (file)
        rv_file_close(self, file);
    accent_differs = result != SWITCH_OK && pane != PANE_ACCENT;
    finish(result, asked, 0, at);
}

/* A switch waiting for the header of its look's file. The core's file task
 * reads it, so a disk that spins up holds that task and the screen keeps
 * drawing; the reads after it find the disk running. */
struct waiting {
    struct rv_file *file;
    char id[RVT_ID_BYTES];
    int dark;
    unsigned accent;
    enum look_pane pane;
    enum follow_cause cause; /* for look_follow once the switch is done */
    struct choices choices;  /* as they were before it */
    int read;                /* the header is there */
    uint8_t header[RVT_HEADER_MAX_BYTES];
};
static struct waiting *waiting;

/* The file of the look `id`; 0 when there is none. */
static int waiting_open(struct waiting *w)
{
    struct look look;
    memset(&look, 0, sizeof look);
    memcpy(look.id, w->id, RVT_ID_BYTES);
    if (look_file_open(&look, &w->file))
        return 1;
    w->file = NULL;
    return 0;
}

static void waiting_close(struct waiting *w)
{
    if (w->file)
        rv_file_close(self, w->file);
    w->file = NULL;
}

static void waited(void)
{
    struct waiting *w = waiting;
    enum follow_cause cause = w->cause;
    waiting = NULL;
    before = &w->choices;
    if (w->read && (w->file || waiting_open(w))) {
        switch_run(w->id, w->dark, w->accent, w->pane, w->file, w->header);
    } else {
        waiting_close(w);
        switch_run(w->id, w->dark, w->accent, w->pane, NULL, NULL);
    }
    before = NULL;
    rv_free(self, w);
    look_follow(cause);
}

static int header_get(void *arg)
{
    struct waiting *w = arg;
    uint32_t got;
    int result = rv_file_read(self, w->file, w->header, RVT_HEADER_MAX_BYTES, &got);
    return result != RV_OK || got == RVT_HEADER_MAX_BYTES ? result : RV_NOT_FOUND;
}

static void header_in(void *arg, int result)
{
    struct waiting *w = arg;
    w->read = result == RV_OK;
    /* The page may still slide in, and disk mode ends the use of an open file. */
    if (page_is_open())
        waiting_close(w);
    page_ready(waited);
}

static int waiting_read(struct waiting *w)
{
    if (!waiting_open(w))
        return 0;
    if (rv_file_async(self, RV_FILE_WHEN_NOW, header_get, header_in, w) == RV_OK)
        return 1;
    waiting_close(w);
    return 0;
}

static void theme_awake(void)
{
    if (waiting && !waiting_read(waiting))
        page_ready(waited);
}

void look_follow(enum follow_cause cause)
{
    if (waiting) {
        if (cause < waiting->cause)
            waiting->cause = cause;
        if (cause == FOLLOW_LOAD) { /* Reset All Settings emptied them */
            choices_read(&waiting->choices);
            waiting->accent = (unsigned)rv_setting_int_get(self, KEY_ACCENT);
        }
        return;
    }
    if (accent_waits && cause == FOLLOW_LOAD)
        accent_next = (unsigned)rv_setting_int_get(self, KEY_ACCENT);
    if (font_change_runs()) {
        if (cause < follow_after)
            follow_after = cause;
        return;
    }
    menu_layout_follow();
    list_rows_follow();
    cover_corners_follow();
    glass_follow();
    menu_covers_follow(cause);
}

/* Starts the header read; 0 when the switch has to read here: no latch holds presses
 * off, no memory, a computer wants the disk, or the file does not open. Opening a theme
 * in the Themes folder waits for a sleeping disk, so that one wakes first. */
static int switch_wait(const char *id, int dark, unsigned accent, enum look_pane pane)
{
    struct waiting *w;
    uint32_t n = 0;
    if (!latch_held() || !disk_ours() || !(w = rv_alloc(self, sizeof *w)))
        return 0;
    memset(w, 0, sizeof *w);
    while (n < RVT_ID_BYTES - 1 && id[n])
        n++;
    memcpy(w->id, id, n);
    if (!id[n]) {
        w->dark = dark;
        w->accent = accent;
        w->pane = pane;
        w->cause = FOLLOW_SCHEDULE;
        choices_read(&w->choices);
        waiting = w;
        if (paged)
            page_open_late(pane);
        if ((id[0] && disk_wake(theme_awake)) || waiting_read(w))
            return 1;
        waiting = NULL;
    }
    rv_free(self, w);
    return 0;
}

/* 0 while another change runs. Presses queued behind it change nothing; the settings
 * follow the screen, or the change that waits once it finishes. */
static int change_begin(void)
{
    if (!accent_waits && !font_change_runs() && latch_begin())
        return 1;
    if (!waiting && !accent_waits)
        settings_write_back(dark_mode_wanted());
    return 0;
}

enum { AT_ONCE, QUIETLY, WITH_PAGE };

static void look_begin(const char *id, int dark, unsigned accent, enum look_pane pane,
                       int how)
{
    if (!change_begin())
        return;
    paged = how == WITH_PAGE;
    problem = 0;
    stood_in = standing_in;
    standing_in = 0;
    if (how == AT_ONCE || !switch_wait(id, dark, accent, pane))
        switch_run(id, dark, accent, pane, NULL, NULL);
}

void look_switch(const char *id, int dark, unsigned accent, enum look_pane pane)
{
    look_begin(id, dark, accent, pane, WITH_PAGE);
}

void look_switch_quietly(const char *id, int dark, unsigned accent)
{
    look_begin(id, dark, accent, PANE_DARK, QUIETLY);
}

void look_switch_at_load(const char *id, int dark, unsigned accent)
{
    look_begin(id, dark, accent, PANE_THEME, AT_ONCE);
}

void look_select(const char *id)
{
    look_switch(id, dark_mode_wanted(), (unsigned)rv_setting_int_get(self, KEY_ACCENT),
                PANE_THEME);
}

static void accent_run(void)
{
    const struct switch_service *switcher = look_switcher_load();
    int waited = accent_waits, asked = dark_mode_wanted();
    accent_waits = 0;
    if (!switcher) {
        problem = part_failure();
        finish(SWITCH_LOAD_FAILED, asked, 1, PANE_ACCENT);
    } else {
        finish(switcher->accent(accent_next), asked, 1, PANE_ACCENT);
    }
    if (waited)
        look_follow(FOLLOW_LOOK);
}

static void accent_awake(void)
{
    if (accent_waits)
        page_ready(accent_run);
}

void look_accent(unsigned accent)
{
    if (accent == look_state.active.accent)
        return;
    int asked = dark_mode_wanted();
    /* No pack holds the colours while Classic light shows Apple's. A switch
     * loads Classic's pack with the accent. Classic dark's pack art takes the
     * accent's hue. A switch derives that art again before the hue. */
    if (!style_loaded() || (style_dark() && !style_from_theme())) {
        /* Classic standing in for a stored theme tries that theme again. */
        char id[RVT_ID_BYTES];
        if (standing_in)
            theme_setting(id);
        look_switch(standing_in ? id : look_state.active.id, asked, accent,
                    PANE_ACCENT);
        return;
    }
    if (!change_begin())
        return;
    problem = 0;
    accent_differs = 0;
    paged = 1;
    accent_next = accent;
    /* The stock artwork comes from the firmware file. */
    accent_waits = latch_held();
    if (accent_waits) {
        page_open_late(PANE_ACCENT);
        if (disk_wake(accent_awake))
            return;
    }
    accent_waits = 0;
    accent_run();
}

/* Whether a font change starts now. Presses queued behind a switch end in one more
 * switch, to the last font they chose. */
static int font_begin(void)
{
    if (waiting || font_change_runs() || !font_due())
        return 0;
    if (!accent_waits && latch_begin())
        return 1;
    font_later();
    return 0;
}

void look_font_chosen(void)
{
    if (!font_begin()) {
        font_paged = font_timer != NULL;
        return;
    }
    paged = 1;
    page_open(PANE_FONT);
    font_change();
}

void look_font(void)
{
    if (!font_begin())
        return;
    font_switch();
    switcher_unload();
    rv_ui_refresh(self, NULL);
    rv_ui_redraw(self);
    latch_finish();
}

void look_unload(void)
{
    if (waiting) {
        rv_file_async_cancel(self, waiting);
        waiting_close(waiting);
        rv_free(self, waiting);
        waiting = NULL;
    }
    accent_waits = 0;
    page_unload();
    int letters = font_change_stop();
    list_rows_restore();
    glass_choose(GLASS_OFF);
    glass_set(NULL);
    glass_follow();
    const struct themed_service *themed = themed_part();
    const struct switch_service *switcher = switcher_load();
    /* Apple's faces read the source's font through this extension's code. */
    if (fonts_streamed() || letters) {
        if (switcher) {
            switcher->fonts(NULL);
        } else {
            /* Without memory for the module Apple's faces close as in disk
             * mode. Letters stay wrong until a restart. */
            FontCache_CloseAll();
            fonts_use("");
        }
    }
    if (switcher && themed)
        switcher->restore_all();
    switcher_unload();
    latch_unload();
    if (themed)
        themed->restore();
    rv_ui_redraw(self);
}
