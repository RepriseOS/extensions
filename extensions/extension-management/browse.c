/* SPDX-License-Identifier: GPL-3.0-only */

/* Settings > Extensions: a Usage row (usage.c) and one row per manifest
 * category that has an installed extension, with Libraries last. A category
 * row opens the list of its extensions, by name, each with its state; the row
 * counts the ones running. Select on an extension opens its page, a canvas
 * with the manifest's description, the libraries it uses or the extensions
 * using it, the reason when it fails to start, its file and its memory. A
 * file the core refused is listed under Other by its file name. The list is
 * read from the core each time it opens; the memory figures on each draw. */

#include "browse.h"
#include "reprise.h"
#include "rv_libc.h"
#include "rv_canvas.h"
#include "rv_ui.h"

rv_extension_handle self;

char *put_text(char *out, const char *end, const char *text)
{
    while (*text && out + 1 < end)
        *out++ = *text++;
    if (out < end)
        *out = 0;
    return out;
}

char *put_size(char *out, const char *end, uint32_t bytes)
{
    return out + rv_format_size(out, (uint32_t)(end - out), bytes);
}

char *put_template(char *out, const char *end, rv_text_id id, const char *a,
                   const char *b)
{
    return out + rv_format(out, (uint32_t)(end - out), rv_text(self, id), a, b);
}

/* Appends template `id` with `value` as its number; returns the new end. */
static char *put_counted(char *out, const char *end, rv_text_id id, uint32_t value)
{
    char number[16];
    rv_format_number(number, sizeof number, value);
    return put_template(out, end, id, number, NULL);
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* The installed extensions, by category, then by label: one heap block for
 * as many as the core counts, freed when the module unloads. */
#define NO_PAGE UINT32_MAX
static struct reprise_extension *listed;
static uint16_t *core_index; /* each one's index for reprise_extension */
static uint32_t listed_count, listed_capacity;
static uint32_t installed_count; /* the core's count when `listed` was read */

/* The switches of a page, from top left to bottom right. */
enum page_switch {
    SWITCH_SMOOTH_MOTION,
    SWITCH_ENABLED,
    SWITCH_LOGGING,
    SWITCHES,
};

static int selected_switch;
static uint32_t page = NO_PAGE; /* the entry the page shows */
static char title[40];

/* Extension `index` as the core reports it at the call. */
static int fetch(uint32_t index, struct reprise_extension *out)
{
    return reprise_extension(index, out);
}

static int is_library(const struct reprise_extension *e)
{
    return e->kind == REPRISE_EXTENSION_KIND_LIBRARY;
}

/* A file the core refused at boot: it has no manifest. */
static int refused(const struct reprise_extension *e)
{
    return e->category == REPRISE_EXTENSION_CATEGORY_NONE && !is_library(e);
}

static int running(uint32_t index)
{
    return reprise_extension_loaded(core_index[index]);
}

/* Extension `index`'s Startup switch. */
static int startup_switch(uint32_t index)
{
    return reprise_extension_startup(index);
}

/* The state of a switch of extension `index`. */
static int switch_state(uint32_t index, int which)
{
    return which == SWITCH_SMOOTH_MOTION ? reprise_extension_smooth_motion(index)
           : which == SWITCH_LOGGING     ? reprise_extension_logging(index)
                                         : startup_switch(index);
}

/* The next switch extension `index` has from `which` on, by `step`, or -1. */
static int find_switch(uint32_t index, int which, int step)
{
    while (which >= 0 && which < SWITCHES &&
           switch_state(index, which) == REPRISE_SWITCH_NONE)
        which += step;
    return which < SWITCHES ? which : -1;
}

/* The state Select gives a switch that shows `state`. */
static int flipped(int state)
{
    return state == REPRISE_SWITCH_ON ? REPRISE_SWITCH_OFF : REPRISE_SWITCH_ON;
}

/* The file name of an entry's path. */
static const char *file_name(const struct reprise_extension *e)
{
    const char *name = e->path;
    for (const char *c = e->path; *c; c++)
        if (*c == '/')
            name = c + 1;
    return name;
}

/* The label of an entry's row: a refused file, or a manifest without a
 * name, shows its file name. */
static const char *label(const struct reprise_extension *e)
{
    return !refused(e) && *e->name ? e->name : file_name(e);
}

static uint32_t row_of(const struct reprise_extension *e);

/* Whether `a` sorts before `b`: by row, then by label. */
static int before(const struct reprise_extension *a, const struct reprise_extension *b)
{
    if (row_of(a) != row_of(b))
        return row_of(a) < row_of(b);
    const char *x = label(a), *y = label(b);
    while (*x && *x == *y)
        x++, y++;
    return (uint8_t)*x < (uint8_t)*y;
}

/* The category rows, in list order. Libraries hold the entries of the kind
 * LIBRARY. Other also holds a refused file and a category this extension
 * does not know. Each row holds a run of `listed` once sorted, and its row's
 * detail: the entries running ("3 Active"). Each line gives a row's callback
 * prefix, manifest category, label, screen and icon id, and its list's text
 * when empty; only Libraries is listed empty. */
#define CATEGORY_ROWS(X)                                                               \
    X(effects, REPRISE_EXTENSION_CATEGORY_EFFECTS, RV_TEXT(effects), "effects", 0)     \
    X(media, REPRISE_EXTENSION_CATEGORY_MEDIA, RV_TEXT(media), "media", 0)             \
    X(codecs, REPRISE_EXTENSION_CATEGORY_CODECS, RV_TEXT(codecs), "codecs", 0)         \
    X(display, REPRISE_EXTENSION_CATEGORY_DISPLAY, RV_TEXT(display), "display", 0)      \
    X(system, REPRISE_EXTENSION_CATEGORY_SYSTEM, RV_TEXT(system), "system", 0)         \
    X(other, REPRISE_EXTENSION_CATEGORY_OTHER, RV_TEXT(other), "other", 0)             \
    X(libraries, REPRISE_EXTENSION_CATEGORY_NONE, RV_TEXT(libraries), "libraries",     \
      RV_TEXT(no_libraries))

enum {

#define CATEGORY_INDEX(name, category_, label_, screen_, empty_) ROW_##name,
    CATEGORY_ROWS(CATEGORY_INDEX) CATEGORIES
};

static struct category {
    uint8_t category;
    rv_text_id label;
    const char *screen;
    char meter[20];
    uint32_t first, count;
} categories[CATEGORIES] = {

#define CATEGORY_ENTRY(name, category_, label_, screen_, empty_)                       \
    [ROW_##name] = {.category = category_, .label = label_, .screen = screen_},
    CATEGORY_ROWS(CATEGORY_ENTRY)};

/* The row listing an entry. */
static uint32_t row_of(const struct reprise_extension *e)
{
    if (refused(e))
        return ROW_other;
    if (is_library(e))
        return ROW_libraries;
    for (uint32_t c = 0; c < ROW_libraries; c++)
        if (categories[c].category == e->category)
            return c;
    return ROW_other;
}

static char line[48]; /* a row's second line, formatted when asked */

/* Reads the list from the core and sorts it in place, by insertion: a few
 * dozen at most. Then marks each category's run. The list is empty when the
 * heap cannot hold it. */
static void read_list(void)
{
    uint32_t count = reprise_extension_count();
    installed_count = count;
    if (count > UINT16_MAX)
        count = UINT16_MAX;
    if (count > listed_capacity) {
        rv_free(self, listed);
        listed = rv_alloc(self, count * (sizeof *listed + sizeof *core_index));
        core_index = (uint16_t *)(listed + count);
        listed_capacity = listed ? count : 0;
    }
    listed_count = 0;
    for (uint32_t i = 0; i < count && listed_count < listed_capacity; i++) {
        struct reprise_extension e;
        if (!fetch(i, &e))
            continue;
        uint32_t j = listed_count++;
        for (; j && before(&e, &listed[j - 1]); j--) {
            listed[j] = listed[j - 1];
            core_index[j] = core_index[j - 1];
        }
        listed[j] = e;
        core_index[j] = (uint16_t)i;
    }
    for (uint32_t c = 0; c < CATEGORIES; c++)
        categories[c].first = categories[c].count = 0;
    for (uint32_t i = 0; i < listed_count; i++) {
        struct category *c = &categories[row_of(&listed[i])];
        if (!c->count)
            c->first = i;
        c->count++;
    }
}

/* A row's state into `out`: "On", or what keeps it from running. */
static const char *state_text(const struct reprise_extension *e, char *out,
                              const char *end)
{
    rv_text_id text;
    switch (e->state) {
    case REPRISE_EXTENSION_STATE_DISABLED:
        text = RV_TEXT_CORE(off);
        break;
    case REPRISE_EXTENSION_STATE_RUNNING:
        text = RV_TEXT_CORE(on);
        break;
    case REPRISE_EXTENSION_STATE_CONFLICT:
        text = RV_TEXT(conflict);
        break;
    case REPRISE_EXTENSION_STATE_NO_LIBRARY:
        if (!e->library)
            return rv_text(self, RV_TEXT(needs_a_library));
        put_template(out, end, RV_TEXT(needs), e->library, NULL);
        return out;
    case REPRISE_EXTENSION_STATE_LIBRARY_SYMBOL:
        if (!e->library)
            return rv_text(self, RV_TEXT(needs_a_newer_library));
        put_template(out, end, RV_TEXT(needs_newer), e->library, NULL);
        return out;
    case REPRISE_EXTENSION_STATE_NO_MEMORY:
        text = RV_TEXT(no_memory);
        break;
    case REPRISE_EXTENSION_STATE_SITE_MISMATCH:
        text = RV_TEXT(site_mismatch);
        break;
    case REPRISE_EXTENSION_STATE_CRASHED:
        text = RV_TEXT(off_after_crash);
        break;
    case REPRISE_EXTENSION_STATE_INCOMPATIBLE:
        text = RV_TEXT(incompatible);
        break;
    case REPRISE_EXTENSION_STATE_TOO_NEW:
        text = RV_TEXT(needs_update);
        break;
    case REPRISE_EXTENSION_STATE_UNREADABLE:
        text = RV_TEXT(unreadable);
        break;
    case REPRISE_EXTENSION_STATE_DUPLICATE:
        text = RV_TEXT(duplicate);
        break;
    default:
        text = RV_TEXT(failed);
    }
    put_text(out, end, rv_text(self, text));
    return out;
}

/* A category row's detail and its pane: the entries running, "3 Active". */
static void update_category_meter(uint32_t which)
{
    struct category *c = &categories[which];
    uint32_t count = 0;
    for (uint32_t i = 0; i < c->count; i++)
        count += running(c->first + i);
    put_counted(c->meter, c->meter + sizeof c->meter, RV_TEXT(active), count);
}

/* An entry's row: its label, and its state with the memory a running
 * extension holds at the draw: "On, 6.0 KB". */
static const char *entry_row(uint32_t index, const char **detail)
{
    struct reprise_extension e;
    if (!fetch(core_index[index], &e))
        e = listed[index];
    char state[40], size[16];
    int active = running(index);
    if (reprise_extension_pending(core_index[index])) {
        *detail = rv_text(self, startup_switch(core_index[index]) == REPRISE_SWITCH_ON
                                    ? RV_TEXT(pending_on)
                                    : RV_TEXT(pending_off));
        return label(&listed[index]);
    }
    if (!active && e.state == REPRISE_EXTENSION_STATE_RUNNING)
        put_text(state, state + sizeof state, rv_text(self, RV_TEXT_CORE(off)));
    else
        state_text(&e, state, state + sizeof state);
    if (active) {
        put_size(size, size + sizeof size, e.live);
        put_template(line, line + sizeof line, RV_TEXT(state_and_memory), state, size);
    } else {
        put_text(line, line + sizeof line, state);
    }
    *detail = line;
    return label(&listed[index]);
}

static void open_page(uint32_t index)
{
    if (index >= listed_count)
        return;
    /* Enabled first, else the one after or before it. */
    selected_switch = find_switch(core_index[index], SWITCH_ENABLED, 1);
    if (selected_switch < 0)
        selected_switch = find_switch(core_index[index], SWITCH_ENABLED, -1);
    page = index;
    put_text(title, title + sizeof title, label(&listed[index]));
    rv_ui_push(self, "extension", NULL);
}

/* The list's rows: Usage, then the categories with an entry, with Libraries
 * always last; `list_rows` holds each category row after the fixed row. */
#define FIXED_ROWS 1
static uint8_t list_rows[FIXED_ROWS + CATEGORIES];
static uint32_t list_row_count;

static uint32_t list_count(const struct rv_context *ctx)
{
    (void)ctx;
    /* The core asks for the count with every text of every row. */
    if (!listed || installed_count != reprise_extension_count())
        read_list();
    list_row_count = FIXED_ROWS;
    for (uint32_t c = 0; c < CATEGORIES; c++)
        if (categories[c].count || c == ROW_libraries)
            list_rows[list_row_count++] = (uint8_t)c;
    return list_row_count;
}

static const char *list_row(const struct rv_context *ctx, uint32_t index,
                            const char **detail)
{
    (void)ctx;
    if (index == 0) {
        usage_used(line, line + sizeof line);
        *detail = line;
        return rv_text(self, RV_TEXT(usage));
    }
    if (index >= list_row_count) {
        *detail = NULL;
        return "";
    }
    update_category_meter(list_rows[index]);
    *detail = categories[list_rows[index]].meter;
    return rv_text(self, categories[list_rows[index]].label);
}

static int list_select(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index == 0)
        rv_ui_push(self, "usage", NULL);
    else if (index < list_row_count)
        rv_ui_push(self, categories[list_rows[index]].screen, NULL);
    return 0;
}

/* A category's list: its run of `listed`. */
static uint32_t category_count(uint32_t which)
{
    update_category_meter(which);
    return categories[which].count;
}

static const char *category_row(uint32_t which, uint32_t index, const char **detail)
{
    const struct category *c = &categories[which];
    if (index >= c->count) {
        *detail = NULL;
        return "";
    }
    return entry_row(c->first + index, detail);
}

static int category_select(uint32_t which, uint32_t index)
{
    if (index < categories[which].count)
        open_page(categories[which].first + index);
    return 0;
}

/* The dynamic list callbacks of one category's screen. */
#define CATEGORY_LIST(name, category_, label_, screen_, empty_)                        \
    static uint32_t name##_count(const struct rv_context *ctx)                         \
    {                                                                                  \
        (void)ctx;                                                                     \
        return category_count(ROW_##name);                                             \
    }                                                                                  \
    static const char *name##_row(const struct rv_context *ctx, uint32_t index,        \
                                  const char **detail)                                 \
    {                                                                                  \
        (void)ctx;                                                                     \
        return category_row(ROW_##name, index, detail);                                \
    }                                                                                  \
    static int name##_select(const struct rv_context *ctx, uint32_t index)             \
    {                                                                                  \
        (void)ctx;                                                                     \
        return category_select(ROW_##name, index);                                     \
    }                                                                                  \
    static const char *name##_caption(const struct rv_context *ctx)                    \
    {                                                                                  \
        (void)ctx;                                                                     \
        return categories[ROW_##name].meter;                                           \
    }
CATEGORY_ROWS(CATEGORY_LIST)

/* The page. The status bar names the extension; below it the version and
 * author with the stability unless stable, the manifest's note when it has
 * one, the description and what keeps it from running. Rows close the page,
 * as on Settings > About: the libraries it uses or the extensions using it,
 * its file and, while it runs, its memory. The libraries it uses share the
 * file's row when both fit. The Smooth Motion switch follows, over a line that
 * says what it costs. The last row holds the Enabled and Logging switches. A
 * page shows the switches the extension has. A refused file's page says why the
 * core refused it above its File row. The Enabled switch is highlighted first
 * and the wheel moves between them. Releasing Select turns the highlighted
 * switch on or off. Menu goes back. */

/* The rows end at the bottom of the canvas. */
#define TOP 10
#define LEFT 10
#define ROWS_FROM_BOTTOM(count) ((count) * RV_GFX_ROW_HEIGHT)
#define PARAGRAPH_SPACING 3 /* between the lines of rv_gfx.paragraph */
#define ROW_TEXT_LEFT 8     /* where rv_gfx.row starts a label and ends a value */
#define CELL_GAP 6          /* least space between a cell's label and value */
#define PROBLEM 0xffc0392bu

/* The selection bar's shape in lists. A rounded bar floats: the rows move up by
 * its margin, and their lines start and end with the text. */
static struct rv_selection_shape shape;

static int text_left(void)
{
    return ROW_TEXT_LEFT + shape.padding;
}

/* What keeps an extension from running, or NULL. */
static const char *problem(const struct reprise_extension *e, char *out,
                           const char *end)
{
    rv_text_id text;
    switch (e->state) {
    case REPRISE_EXTENSION_STATE_DISABLED:
    case REPRISE_EXTENSION_STATE_RUNNING:
        return NULL;
    case REPRISE_EXTENSION_STATE_CONFLICT:
        put_template(out, end, RV_TEXT(conflicts_with),
                     e->holder ? e->holder : "RepriseOS", NULL);
        return out;
    case REPRISE_EXTENSION_STATE_NO_LIBRARY:
        if (!e->library)
            return rv_text(self, RV_TEXT(needs_a_library));
        put_template(out, end, RV_TEXT(needs_library), e->library, NULL);
        return out;
    case REPRISE_EXTENSION_STATE_LIBRARY_SYMBOL:
        if (!e->library)
            return rv_text(self, RV_TEXT(needs_a_newer_library));
        put_template(out, end, RV_TEXT(needs_newer_library), e->library, NULL);
        return out;
    case REPRISE_EXTENSION_STATE_NO_MEMORY:
        text = RV_TEXT(not_enough_memory);
        break;
    case REPRISE_EXTENSION_STATE_SITE_MISMATCH:
        text = RV_TEXT(not_for_this_firmware);
        break;
    case REPRISE_EXTENSION_STATE_CRASHED:
        text = RV_TEXT(turned_off_after_crash);
        break;
    default:
        text = RV_TEXT(could_not_load);
    }
    return rv_text(self, text);
}

/* What a refused file's page says under its state. */
static const char *refusal(const struct reprise_extension *e)
{
    switch (e->state) {
    case REPRISE_EXTENSION_STATE_INCOMPATIBLE:
        return rv_text(self, RV_TEXT(incompatible_help));
    case REPRISE_EXTENSION_STATE_TOO_NEW:
        return rv_text(self, RV_TEXT(too_new_help));
    case REPRISE_EXTENSION_STATE_DUPLICATE:
        return rv_text(self, RV_TEXT(duplicate_help));
    case REPRISE_EXTENSION_STATE_NO_MEMORY:
        return rv_text(self, RV_TEXT(no_memory_help));
    default:
        return rv_text(self, RV_TEXT(unreadable_help));
    }
}

/* Whether a running library with id `id` is installed. */
static int library_running(const char *id)
{
    for (uint32_t i = 0; i < listed_count; i++)
        if (running(i) && same(listed[i].id, id))
            return 1;
    return 0;
}

/* The libraries extension `index` lists, by id: the required ones and the
 * optional ones that run, without the core's own `reprise`; their count in
 * *count. */
static void uses_text(uint32_t index, char *out, const char *end, uint32_t *count)
{
    char *at = put_text(out, end, "");
    const char *id;
    int optional;
    *count = 0;
    for (uint32_t n = 0; (id = reprise_extension_library(index, n, &optional)); n++) {
        if (same(id, "reprise") || (optional && !library_running(id)))
            continue;
        at = put_text(at, end, (*count)++ ? ", " : "");
        at = put_text(at, end, id);
    }
}

/* The running extensions whose manifest lists `library`, by name; their count in
 * *count. */
static void users_text(const struct reprise_extension *library, char *out,
                       const char *end, uint32_t *count)
{
    char *at = put_text(out, end, "");
    *count = 0;
    for (uint32_t i = 0; i < listed_count; i++) {
        if (is_library(&listed[i]) || !running(i))
            continue;
        const char *id;
        for (uint32_t n = 0; (id = reprise_extension_library(core_index[i], n, NULL));
             n++)
            if (same(id, library->id)) {
                at = put_text(at, end, (*count)++ ? ", " : "");
                at = put_text(at, end, label(&listed[i]));
                break;
            }
    }
}

/* A row's value beside `label`: `names` when they fit, else their count
 * ("6 Extensions"). */
static const char *fitting(int width, const char *label, const char *names,
                           uint32_t count, rv_text_id one, rv_text_id many, char *out,
                           const char *end)
{
    int room = width - 2 * text_left() - rv_gfx_measure(RV_FONT_TITLE, label) - 12;
    if (rv_gfx_measure(RV_FONT_TITLE, names) <= room)
        return names;
    put_counted(out, end, count == 1 ? one : many, count);
    return out;
}

static const char *switch_text(int state)
{
    return rv_text(self,
                   state == REPRISE_SWITCH_ON ? RV_TEXT_CORE(on) : RV_TEXT_CORE(off));
}

/* A row, or its left cell with the right cell in `right`. */
struct page_row {
    const char *label, *value;
    const struct page_row *right;
};

/* A row's line in the separator colour. */
static void draw_rule(int width, int y)
{
    int inset = shape.radius ? text_left() : 0;
    struct rv_rect rule = {(int16_t)inset, (int16_t)y, (int16_t)(width - 2 * inset), 1};
    rv_gfx_fill(&rule, rv_gfx_color(RV_COLOR_ROLE_SEPARATOR));
}

/* A cell, drawn as rv_gfx_row draws a row, across `width` from `x`. */
static void draw_cell(int x, int y, int width, const struct page_row *cell,
                      int highlighted)
{
    rv_color ink = rv_gfx_color(RV_COLOR_ROLE_TEXT),
             detail = rv_gfx_color(RV_COLOR_ROLE_DIM);
    if (highlighted) {
        if (!shape.radius)
            rv_gfx_selection_bar(&(struct rv_rect){(int16_t)x, (int16_t)y,
                                                   (int16_t)width, RV_GFX_ROW_HEIGHT},
                                 0);
        ink = detail = rv_gfx_color(RV_COLOR_ROLE_HIGHLIGHT_TEXT);
    }
    int top = y + (RV_GFX_ROW_HEIGHT - rv_gfx_line_height(RV_FONT_TITLE) + 2) / 2;
    rv_gfx_text(x + text_left(), top, RV_FONT_TITLE, ink, cell->label);
    rv_gfx_text(x + width - text_left() - rv_gfx_measure(RV_FONT_TITLE, cell->value),
                top, RV_FONT_TITLE, detail, cell->value);
}

/* A switch from `left` to `right`. Beside a rounded bar it is a tile as high as
 * the bar in lists, 2 px lower than the row, and its text moves down with it. */
static void draw_switch(int left, int right, int y, const struct page_row *cell,
                        int highlighted)
{
    if (shape.radius) {
        struct rv_canvas canvas;
        rv_canvas_begin(&canvas, right, y);
        rv_canvas_tile(&canvas, left, y + 2, right - left, RV_GFX_ROW_HEIGHT - 2,
                       highlighted ? RV_CELL_STATE_EDITING : RV_CELL_STATE_IDLE);
        left -= shape.margin; /* the text of the rows starts at the margin */
        right += shape.margin;
        y++;
    }
    draw_cell(left, y, right - left, cell, highlighted);
}

/* The width `cell` needs. */
static int cell_width(const struct page_row *cell)
{
    return 2 * text_left() + CELL_GAP + rv_gfx_measure(RV_FONT_TITLE, cell->label) +
           rv_gfx_measure(RV_FONT_TITLE, cell->value);
}

/* Where the right cell of a shared row starts: the middle, or further left when
 * the cell needs more than half. */
static int cell_split(int width, const struct page_row *right)
{
    int split = width - cell_width(right);
    return split > width / 2 ? width / 2 : split;
}

/* `count` rows from `y` down, each under its line. */
static void draw_rows(int width, int y, const struct page_row *rows, int count)
{
    for (int i = 0; i < count; i++, y += RV_GFX_ROW_HEIGHT) {
        const struct page_row *right = rows[i].right;
        int split = right ? cell_split(width, right) : width;
        draw_rule(width, y);
        draw_cell(0, y, split, &rows[i], 0);
        if (right) {
            struct rv_rect divider = {(int16_t)split, (int16_t)y, 1, RV_GFX_ROW_HEIGHT};
            rv_gfx_fill(&divider, rv_gfx_color(RV_COLOR_ROLE_SEPARATOR));
            draw_cell(split, y, width - split, right, 0);
        }
    }
}

/* The bottom row: Enabled in its left cell and Logging in its right cell, or
 * the only one of them across it. */
static void draw_switches(int width, int y, int startup, int log_state)
{
    if (!shape.radius)
        draw_rule(width, y);
    struct page_row enabled = {rv_text(self, RV_TEXT(enabled)), switch_text(startup),
                               NULL};
    struct page_row log = {rv_text(self, RV_TEXT(logging)), switch_text(log_state),
                           NULL};
    int left = shape.margin, right = width - shape.margin;
    if (log_state == REPRISE_SWITCH_NONE || startup == REPRISE_SWITCH_NONE) {
        draw_switch(left, right, y, startup == REPRISE_SWITCH_NONE ? &log : &enabled,
                    selected_switch != SWITCH_SMOOTH_MOTION);
        return;
    }
    int split = cell_split(width, &log), gap = shape.margin / 2;
    draw_switch(left, split - gap, y, &enabled, selected_switch == SWITCH_ENABLED);
    draw_switch(split + gap, right, y, &log, selected_switch == SWITCH_LOGGING);
}

/* The height of the Smooth Motion switch with the line under it. */
static int smooth_motion_height(void)
{
    return RV_GFX_ROW_HEIGHT + rv_gfx_line_height(RV_FONT_TEXT) + 2;
}

static void draw_smooth_motion(int width, int y, int state)
{
    struct page_row row = {rv_text(self, RV_TEXT(smooth_motion)), switch_text(state),
                           NULL};
    if (!shape.radius)
        draw_rule(width, y);
    draw_switch(shape.margin, width - shape.margin, y, &row,
                selected_switch == SWITCH_SMOOTH_MOTION);
    rv_gfx_text(text_left(), y + RV_GFX_ROW_HEIGHT, RV_FONT_TEXT,
                rv_gfx_color(RV_COLOR_ROLE_DIM),
                rv_text(self, RV_TEXT(smooth_motion_detail)));
}

/* Alpha and beta as a pill in the stock highlight blue or the capacity bar's
 * orange, right-aligned on the text line at `y`, its label on the same
 * baseline. The box leaves 2 px above and below the capitals: the font leaves
 * 1 px above them and the descender space below, so it starts 1 px above the
 * line and is the line height less 1 px tall. Returns the y below it, or `y`
 * when stable or unset; *left is the x the text before it ends at. */
static int stability_pill(int width, int y, uint8_t stability, int *left)
{
    static const rv_text_id names[] = {0, RV_TEXT(alpha), RV_TEXT(beta), 0};
    *left = width - LEFT;
    if (!names[stability & 3])
        return y;
    const char *name = rv_text(self, names[stability & 3]);
    rv_color c = stability == 1 ? 0xffde894eu : 0xff0084dcu;
    int16_t w = (int16_t)(rv_gfx_measure(RV_FONT_TEXT, name) + 12),
            h = (int16_t)(rv_gfx_line_height(RV_FONT_TEXT) - 1);
    int16_t x = (int16_t)(width - LEFT - w), top = (int16_t)(y - 1);
    /* The corners round off with a 1.5 px radius. The rounded corner covers
     * 54 % of the corner pixel and nearly all of its neighbours. The box at
     * alpha 0x8b shows only at the corners, under the two opaque bands. */
    struct rv_rect r = {x, top, w, h};
    rv_gfx_fill(&r, (c & 0xffffffu) | 0x8b000000u);
    r.y = (int16_t)(top + 1);
    r.height = (int16_t)(h - 2);
    rv_gfx_fill(&r, c);
    r = (struct rv_rect){(int16_t)(x + 1), top, (int16_t)(w - 2), h};
    rv_gfx_fill(&r, c);
    rv_gfx_text(x + 6, y, RV_FONT_TEXT, 0xffffffffu, name);
    *left = x - 6;
    return top + h;
}

static void page_draw(const struct rv_context *ctx, int width, int height)
{
    (void)ctx;
    struct rv_rect all = {0, 0, (int16_t)width, (int16_t)height};
    rv_gfx_fill(&all, rv_gfx_color(RV_COLOR_ROLE_BACKGROUND));
    if (page >= listed_count)
        return;
    rv_ui_selection_shape(&shape);
    int bottom = height - shape.margin;
    struct reprise_extension e;
    if (!fetch(core_index[page], &e))
        e = listed[page];
    char text[72], names[128], counted[24], memory[40];
    int step = rv_gfx_line_height(RV_FONT_TEXT) + PARAGRAPH_SPACING;
    int across = width - 2 * LEFT;
    struct page_row rows[3];
    int count = 0;
    struct page_row file = {rv_text(self, RV_TEXT(file)), file_name(&e), NULL};
    struct page_row uses = {NULL, NULL, &file}; /* beside the file when they fit */

    if (!refused(&e)) {
        uint32_t n;
        int library = is_library(&e);
        if (library)
            users_text(&e, names, names + sizeof names, &n);
        else
            uses_text(core_index[page], names, names + sizeof names, &n);
        const char *label = rv_text(self, library ? RV_TEXT(used_by) : RV_TEXT(uses));
        struct page_row left = {label, names, &file};
        if (!library && n && cell_width(&left) <= cell_split(width, &file))
            uses = left;
        else if (library || n)
            rows[count++] = (struct page_row){
                label,
                n ? fitting(width, label, names, n,
                            library ? RV_TEXT(extension_count_one)
                                    : RV_TEXT(library_count_one),
                            library ? RV_TEXT(extension_count) : RV_TEXT(library_count),
                            counted, counted + sizeof counted)
                  : rv_text(self, RV_TEXT_CORE(none)),
                NULL};
    }
    rows[count++] = uses.label ? uses : file;
    if (running(page)) {
        char live[16], peak[16];
        put_size(live, live + sizeof live, e.live);
        put_size(peak, peak + sizeof peak, e.peak);
        put_template(memory, memory + sizeof memory, RV_TEXT(peak), live, peak);
        rows[count++] = (struct page_row){rv_text(self, RV_TEXT(memory)), memory, NULL};
    }
    int smooth_motion = switch_state(core_index[page], SWITCH_SMOOTH_MOTION);
    int log_state = switch_state(core_index[page], SWITCH_LOGGING);
    int startup = startup_switch(core_index[page]);
    int switches = log_state != REPRISE_SWITCH_NONE || startup != REPRISE_SWITCH_NONE;
    int top = bottom - ROWS_FROM_BOTTOM(count + switches);
    if (smooth_motion != REPRISE_SWITCH_NONE)
        top -= smooth_motion_height();
    draw_rows(width, top, rows, count);
    if (smooth_motion != REPRISE_SWITCH_NONE)
        draw_smooth_motion(width, top + ROWS_FROM_BOTTOM(count), smooth_motion);
    if (switches)
        draw_switches(width, bottom - ROWS_FROM_BOTTOM(1), startup, log_state);

    if (refused(&e)) {
        rv_gfx_text(LEFT, TOP, RV_FONT_TITLE, rv_gfx_color(RV_COLOR_ROLE_TEXT),
                    state_text(&e, text, text + sizeof text));
        int y = TOP + rv_gfx_line_height(RV_FONT_TITLE) + 10;
        int room = top - y - 10;
        rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT,
                         rv_gfx_color(RV_COLOR_ROLE_PARAGRAPH), refusal(&e),
                         room > 0 ? (uint32_t)(room / step) : 0);
        return;
    }

    int y = TOP;
    const char *version = *e.version ? e.version : rv_text(self, RV_TEXT(unknown));
    put_template(text, text + sizeof text,
                 *e.author ? RV_TEXT(version_by) : RV_TEXT(version), version, e.author);
    /* The version line wraps before the pill, at most onto a second line. */
    int left;
    int pill = stability_pill(width, y, e.stability, &left);
    y = rv_gfx_paragraph(LEFT, y, left - LEFT, RV_FONT_TITLE,
                         rv_gfx_color(RV_COLOR_ROLE_TEXT), text, 2);
    if (y < pill)
        y = pill;
    if (*e.note)
        y = rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT,
                             rv_gfx_color(RV_COLOR_ROLE_DIM), e.note, 1);
    y += 10;

    char reason[64];
    const char *why = problem(&e, reason, reason + sizeof reason);
    int room = top - y - 10;
    if (why)
        room -= rv_gfx_line_height(RV_FONT_TITLE);
    y = rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT,
                         rv_gfx_color(RV_COLOR_ROLE_PARAGRAPH), e.description,
                         room > 0 ? (uint32_t)(room / step) : 0);
    if (why)
        rv_gfx_text(LEFT, y, RV_FONT_TITLE, PROBLEM, why);
}

/* The state the last switch of the open page asked for. The core saves after the
 * switch moved and puts it back when that fails, so a timer looks for a while. */
enum { SAVE_CHECK_MS = 500, SAVE_CHECKS = 20 };
static int asked_startup;
static struct rv_timer *save_timer;
static uint32_t save_checks;

/* Reports a switch the core put back, once, and closes the restart question. */
static int save_failed(void)
{
    if (page >= listed_count || startup_switch(core_index[page]) == asked_startup)
        return 0;
    asked_startup = startup_switch(core_index[page]);
    rv_timer_stop(self, &save_timer);
    rv_ui_invalidate(self, NULL);
    rv_ui_refresh(self, "extensions");
    if (rv_ui_push(self, "save-error", NULL) != RV_OK)
        return 0;
    rv_ui_close(self, "restart");
    return 1;
}

static void check_save(void *arg)
{
    (void)arg;
    if (!save_failed() && !--save_checks)
        rv_timer_stop(self, &save_timer);
}

static int page_input(const struct rv_context *ctx, const struct rv_input *input)
{
    if (page >= listed_count)
        return 0;
    uint32_t index = core_index[page];
    if (selected_switch < 0)
        return 0;
    if (input->kind == RV_INPUT_KIND_WHEEL) {
        int step = input->delta < 0 ? -1 : 1;
        int next = find_switch(index, selected_switch + step, step);
        if (next >= 0) {
            selected_switch =
                rv_canvas_step(selected_switch, next - selected_switch, SWITCHES - 1);
            rv_ui_invalidate(ctx->self, NULL);
        }
        return 1;
    }
    if (input->button != RV_BUTTON_CENTER)
        return 0;
    if (input->kind != RV_INPUT_KIND_RELEASE)
        return input->kind == RV_INPUT_KIND_PRESS;
    int state = flipped(switch_state(index, selected_switch));
    if (selected_switch == SWITCH_ENABLED) {
        if (reprise_extension_startup_set(index, state) != RV_OK) {
            rv_ui_push(self, "save-error", NULL);
            return 1;
        }
        asked_startup = state;
        save_checks = SAVE_CHECKS;
        if (!save_timer)
            save_timer = rv_timer_repeat(self, SAVE_CHECK_MS, check_save, NULL);
        rv_ui_invalidate(ctx->self, NULL);
        rv_ui_refresh(self, "extensions");
        if (reprise_restart_pending())
            rv_ui_push(self, "restart", NULL);
    } else if ((selected_switch == SWITCH_LOGGING
                    ? reprise_extension_logging_set(index, state)
                    : reprise_extension_smooth_motion_set(index, state)) == RV_OK)
        rv_ui_invalidate(ctx->self, NULL);
    return 1;
}

static int restart_chosen(const struct rv_context *ctx, uint32_t index)
{
    (void)ctx;
    if (index)
        return !save_failed();
    (void)reprise_restart();
    if (save_failed())
        return 0;
    return rv_ui_push(self, "restart-error", NULL) != RV_OK;
}

static const rv_text_id restart_buttons[] = {RV_TEXT(restart_now), RV_TEXT_CORE(later)};
static const rv_text_id dismiss[] = {RV_TEXT(dismiss)};

static void page_closed(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_stop(self, &save_timer);
}

/* A category's screen, over its callbacks and meter. */
#define CATEGORY_SCREEN(name, category_, label_, screen_, empty_)                      \
    RV_SCREEN_DYNAMIC_LIST(                                                            \
        screen_, label_, name##_count, name##_row, .dynamic.select = name##_select,    \
        .dynamic.detail = RV_DETAIL_BELOW_SUBMENU, .dynamic.empty = empty_,            \
        .caption_text = name##_caption, .bitmap = RV_BITMAP(screen_)),

static const char *meter_text(const struct rv_context *ctx)
{
    static char meter[24]; /* "4 Installed" */
    (void)ctx;
    put_counted(meter, meter + sizeof meter, RV_TEXT(installed), listed_count);
    return meter;
}

static const char *title_text(const struct rv_context *ctx)
{
    (void)ctx;
    return title;
}

static const struct rv_screen screens[] = {
    RV_SCREEN_DIALOG("restart", RV_TEXT(extensions), RV_TEXT(restart_question),
                     RV_TEXT(restart_detail), restart_buttons, restart_chosen,
                     .dialog.initial = 1),
    RV_SCREEN_DIALOG("save-error", RV_TEXT(extensions), RV_TEXT(save_error), 0, dismiss,
                     NULL),
    RV_SCREEN_DIALOG("restart-error", RV_TEXT(extensions), RV_TEXT(restart_error), 0,
                     dismiss, NULL),
    RV_SCREEN_DYNAMIC_LIST(
        "extensions", RV_TEXT(extensions), list_count, list_row,
        .dynamic.select = list_select, .dynamic.detail = RV_DETAIL_BELOW_SUBMENU,
        .dynamic.empty = RV_TEXT(update_repriseos), .caption_text = meter_text,
        .bitmap = RV_BITMAP("extensions")),
    RV_SCREEN_CANVAS("extension", 0, page_draw, page_input, .title_text = title_text,
                     .closed = page_closed),
    RV_SCREEN_CANVAS("usage", RV_TEXT(memory_usage), usage_draw, usage_input,
                     .canvas.background = RV_BACKGROUND_ABOUT),
    CATEGORY_ROWS(CATEGORY_SCREEN)};

static void unload(void)
{
    rv_free(self, listed);
}

RV_DESCRIPTOR(module, RV_SCREENS(screens), .unload = unload);

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
