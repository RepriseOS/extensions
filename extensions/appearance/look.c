/* SPDX-License-Identifier: GPL-3.0-only */

#include "look.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "assets.h"
#include "choices.h"
#include "cover_background.h"
#include "cover_corners.h"
#include "dark_mode.h"
#include "fonts.h"
#include "glass_views.h"
#include "latch.h"
#include "list_rows.h"
#include "playback_bar.h"
#include "menu_layout.h"
#include "render.h"
#include "rv_libc.h"
#include "selection_bar.h"
#include "services.h"
#include "style.h"
#include "theme.h"
#include <stddef.h>

struct look_state look_state;
static int switcher_loaded; /* the switch module is held until finish releases it */
static int busy;            /* a switch is writing settings */
static int theming_off;     /* a restore failed: no theming until the next boot */
static rv_text_id problem;  /* what the last switch could not do; 0 for nothing */
static enum look_pane problem_at; /* the pane that shows it */
static int font_failed;           /* the last font change; the Font pane says so */
static int
    standing_in;     /* Classic is on screen for a stored theme whose file is missing */
static int stood_in; /* it was before the switch that runs */

/* The canvas roles handed to the core. */
static rv_color canvas_roles[RV_COLOR_ROLE_COUNT];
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
        return font_failed ? rv_text(self, RV_TEXT(problem, not_enough_memory)) : NULL;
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
    const struct look *active = &look_state.active;
    look_state.stock_checked = 0;
    if (active->id[0] && !theme_file_matches(active->id, active->header_crc)) {
        assets_drop();
        assets_bind();
    }
}

#define OPAQUE 0xff000000u

static rv_color argb(const uint8_t *color)
{
    return OPAQUE | (uint32_t)color[0] << 16 | (uint32_t)color[1] << 8 | color[2];
}

/* Classic with a square bar is no look, so another theme can set one. */
static int hand_over(void)
{
    return rv_ui_look_set(self, pages.colors || pages.radius ? &pages : NULL);
}

static void apply_roles(void)
{
    uint8_t bar[3][4];
    if (!style_not_stock()) {
        pages.colors = NULL;
        hand_over();
        return;
    }
    canvas_roles[RV_COLOR_ROLE_BACKGROUND] = argb(style_color(RVT_ROLE_BACKGROUND));
    canvas_roles[RV_COLOR_ROLE_TEXT] = argb(style_color(RVT_ROLE_TEXT));
    canvas_roles[RV_COLOR_ROLE_HIGHLIGHT] = argb(style_color(RVT_ROLE_SELECTION));
    canvas_roles[RV_COLOR_ROLE_HIGHLIGHT_TEXT] = argb(style_color(RVT_ROLE_ON_ACCENT));
    canvas_roles[RV_COLOR_ROLE_DIM] = argb(style_color(RVT_ROLE_DIM));
    canvas_roles[RV_COLOR_ROLE_PARAGRAPH] = argb(style_color(RVT_ROLE_PARAGRAPH));
    canvas_roles[RV_COLOR_ROLE_ACCENT_TEXT] = argb(style_color(RVT_ROLE_ACCENT_TEXT));
    canvas_roles[RV_COLOR_ROLE_FILL] = argb(style_color(RVT_ROLE_FILL));
    canvas_roles[RV_COLOR_ROLE_SEPARATOR] = argb(style_color(RVT_ROLE_SEPARATOR));
    canvas_roles[RV_COLOR_ROLE_ACCENT_WASH] = argb(style_color(RVT_ROLE_ACCENT_WASH));
    /* The bar the lists get: the look's stops, or the stock ones when the
     * stock bar stays. The RAM renderer draws no bottom line. */
    if (style_selection_bar(bar)) {
        canvas_roles[RV_COLOR_ROLE_SELECTION_TOP_LINE] = argb(bar[2]);
        canvas_roles[RV_COLOR_ROLE_SELECTION_START] = argb(bar[0]);
        canvas_roles[RV_COLOR_ROLE_SELECTION_END] =
            canvas_roles[RV_COLOR_ROLE_SELECTION_BOTTOM_LINE] = argb(bar[1]);
    } else {
        canvas_roles[RV_COLOR_ROLE_SELECTION_TOP_LINE] =
            OPAQUE | SelectionBarColor_TopLine;
        canvas_roles[RV_COLOR_ROLE_SELECTION_START] =
            OPAQUE | SelectionBarColor_GradientStart;
        canvas_roles[RV_COLOR_ROLE_SELECTION_END] =
            OPAQUE | SelectionBarColor_GradientEnd;
        canvas_roles[RV_COLOR_ROLE_SELECTION_BOTTOM_LINE] =
            OPAQUE | SelectionBarColor_BottomLine;
    }
    pages.colors = canvas_roles;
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
    switcher_loaded = rv_module_load(self, SWITCH_MODULE) == RV_OK;
    return switcher_loaded ? rv_module_service(self, SWITCH_MODULE) : NULL;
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

static void font_retry(void *arg)
{
    (void)arg;
    font_timer = NULL;
    look_font();
}

static void font_later(void)
{
    if (!font_timer)
        font_timer = rv_timer_start(self, FONT_POLL_MS, font_retry, NULL);
    font_failed = !font_timer;
}

/* Whether the fonts the Font setting and the look ask for are to be switched
 * to now: 0 when they are on the screen or wait for a glyph pass. */
static int font_due(void)
{
    font_failed = 0;
    if (fonts_drawn(fonts_wanted()))
        return 0;
    if (fonts_settled())
        return 1;
    font_later();
    return 0;
}

/* Those fonts from the switch module, held or loaded here; the caller lets
 * it go. */
static void font_switch(void)
{
    const struct switch_service *switcher =
        switcher_loaded ? rv_module_service(self, SWITCH_MODULE) : switcher_load();
    font_failed = !switcher || !switcher->fonts(fonts_wanted());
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
    if ((!accent || other) && font_due())
        font_switch();
    switcher_unload();
    settings_write_back(asked);
    apply_roles();
    /* Binding again after an accent change makes the core decode the
     * pictures on screen anew, so tinted extension bitmaps take the colour. */
    if (!assets_bind() && !accent && !problem) {
        problem = RV_TEXT(problem, artwork_held);
        problem_at = PANE_THEME;
    }
    if (!render_bind(style_not_stock()) && !problem) {
        problem = RV_TEXT(problem, not_enough_memory);
        problem_at = pane;
    }
    selection_bar_apply();
    cover_background_follow();
    rv_ui_refresh(self, "theme");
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
    memset(&look, 0, sizeof look);
    if (id[0]) {
        enum theme_result opened = header ? theme_header(header, id, dark, &look, &pack)
                                          : theme_open(id, dark, &file, &look, &pack);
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
    if (!id[0] && !(header ? look_header_place(header, &look, &pack)
                           : look_file_open(&look, &file) &&
                                 look_pack_place(file, &look, &pack))) {
        problem =
            dark ? RV_TEXT(problem, load_dark_artwork) : RV_TEXT(problem, load_classic);
        if (dark)
            at = PANE_DARK;
    } else if (!(switcher = switcher_load())) {
        problem = RV_TEXT(problem, not_enough_memory);
    } else {
        cover_background_before();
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
    uint8_t header[RVT_HEADER_MAX_BYTES];
};
static struct waiting *waiting;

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
    enum follow_cause cause = w->cause;
    waiting = NULL;
    before = &w->choices;
    if (result == RV_OK) {
        switch_run(w->id, w->dark, w->accent, w->pane, w->file, w->header);
    } else {
        rv_file_close(self, w->file);
        switch_run(w->id, w->dark, w->accent, w->pane, NULL, NULL);
    }
    before = NULL;
    rv_free(self, w);
    look_follow(cause);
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
    menu_layout_follow();
    list_rows_follow();
    playback_bar_follow();
    cover_corners_follow();
    glass_follow();
    menu_covers_follow(cause);
}

/* Opens the look's file and starts the header read; 0 when the switch has to
 * read here: no latch holds presses off, no memory, or the file does not open. */
static int switch_wait(const char *id, int dark, unsigned accent, enum look_pane pane)
{
    struct look look;
    struct waiting *w;
    uint32_t n = 0;
    if (!latch_held() || !(w = rv_alloc(self, sizeof *w)))
        return 0;
    memset(&look, 0, sizeof look);
    while (n < RVT_ID_BYTES - 1 && id[n])
        n++;
    memcpy(look.id, id, n);
    if (!id[n] && look_file_open(&look, &w->file)) {
        memcpy(w->id, look.id, RVT_ID_BYTES);
        w->dark = dark;
        w->accent = accent;
        w->pane = pane;
        w->cause = FOLLOW_SCHEDULE;
        choices_read(&w->choices);
        waiting = w;
        if (rv_file_async(self, RV_FILE_WHEN_NOW, header_get, header_in, w) == RV_OK)
            return 1;
        waiting = NULL;
        rv_file_close(self, w->file);
    }
    rv_free(self, w);
    return 0;
}

static void look_begin(const char *id, int dark, unsigned accent, enum look_pane pane,
                       int wait)
{
    if (!latch_begin()) {
        /* Presses queued behind a switch change nothing; the settings follow the
         * screen, or the waiting switch once it finishes. */
        if (!waiting)
            settings_write_back(dark_mode_wanted());
        return;
    }
    problem = 0;
    stood_in = standing_in;
    standing_in = 0;
    if (!wait || !switch_wait(id, dark, accent, pane))
        switch_run(id, dark, accent, pane, NULL, NULL);
}

void look_switch(const char *id, int dark, unsigned accent, enum look_pane pane)
{
    look_begin(id, dark, accent, pane, 1);
}

void look_switch_at_load(const char *id, int dark, unsigned accent)
{
    look_begin(id, dark, accent, PANE_THEME, 0);
}

void look_select(const char *id)
{
    look_switch(id, dark_mode_wanted(), (unsigned)rv_setting_int_get(self, KEY_ACCENT),
                PANE_THEME);
}

void look_accent(unsigned accent)
{
    const struct switch_service *switcher;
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
    if (!latch_begin()) {
        if (!waiting)
            settings_write_back(asked);
        return;
    }
    problem = 0;
    accent_differs = 0;
    if (!(switcher = switcher_load())) {
        problem = RV_TEXT(problem, not_enough_memory);
        finish(SWITCH_LOAD_FAILED, asked, 1, PANE_ACCENT);
        return;
    }
    finish(switcher->accent(accent), asked, 1, PANE_ACCENT);
}

void look_font(void)
{
    if (waiting || !font_due())
        return;
    /* Presses queued behind a switch end in one more switch, to the last font
     * they chose. */
    if (!latch_begin()) {
        font_later();
        return;
    }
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
        rv_file_close(self, waiting->file);
        rv_free(self, waiting);
        waiting = NULL;
    }
    list_rows_restore();
    glass_choose(GLASS_OFF);
    glass_set(NULL);
    glass_follow();
    const struct switch_service *switcher = switcher_load();
    /* Apple's faces read the source's font through this extension's code. */
    if (fonts_streamed()) {
        if (switcher) {
            switcher->fonts(NULL);
        } else {
            /* Without memory for the module Apple's faces close as in disk
             * mode. Letters stay wrong until a restart. */
            FontCache_CloseAll();
            fonts_use("");
        }
    }
    if (switcher)
        switcher->restore_all();
    switcher_unload();
    assets_release();
    assets_drop();
    latch_unload();
    render_bind(0);
    selection_bar_restore();
    pages.colors = NULL;
    hand_over();
    rv_ui_redraw(self);
}
