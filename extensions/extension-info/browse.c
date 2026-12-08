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
#include "rv_ui.h"

static rv_extension_handle self;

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

static char *put_number(char *out, const char *end, uint32_t value)
{
    return out + rv_format_number(out, (uint32_t)(end - out), value);
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* The installed extensions, by category, then by label. */
#define MAX_LISTED 64
static struct reprise_extension listed[MAX_LISTED];
static uint8_t core_index[MAX_LISTED]; /* each one's index for reprise_extension */
static uint32_t listed_count;
static uint32_t page = MAX_LISTED; /* the entry the page shows */
static char title[40];

/* Extension `index` as the core reports it at the call. */
static int fetch(uint32_t index, struct reprise_extension *out)
{
    return reprise_extension && (reprise_extension)(index, out);
}

static int is_library(const struct reprise_extension *e)
{
    return e->kind == REPRISE_KIND_LIBRARY;
}

/* A file the core refused at boot: it has no manifest. */
static int refused(const struct reprise_extension *e)
{
    return e->category == REPRISE_CATEGORY_NONE && !is_library(e);
}

static int running(const struct reprise_extension *e)
{
    return e->state == REPRISE_EXTENSION_RUNNING;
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
    X(effects, REPRISE_CATEGORY_EFFECTS, "Effects", "effects", NULL)                   \
    X(media, REPRISE_CATEGORY_MEDIA, "Media", "media", NULL)                           \
    X(codecs, REPRISE_CATEGORY_CODECS, "Codecs", "codecs", NULL)                       \
    X(system, REPRISE_CATEGORY_SYSTEM, "System", "system", NULL)                       \
    X(other, REPRISE_CATEGORY_OTHER, "Other", "other", NULL)                           \
    X(libraries, REPRISE_CATEGORY_NONE, "Libraries", "libraries", "No Libraries")

enum {

#define CATEGORY_INDEX(name, category_, label_, screen_, empty_) ROW_##name,
    CATEGORY_ROWS(CATEGORY_INDEX) CATEGORIES
};

static struct category {
    uint8_t category;
    const char *label;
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

static char line[48];  /* a row's second line, formatted when asked */
static char meter[24]; /* the list's pane: "4 Installed" */

/* Reads the list from the core and sorts it in place, by insertion: a few
 * dozen at most. Then marks each category's run. */
static void read_list(void)
{
    uint32_t count = reprise_extension_count ? (reprise_extension_count)() : 0;
    listed_count = 0;
    for (uint32_t i = 0; i < count && listed_count < MAX_LISTED; i++) {
        struct reprise_extension e;
        if (!fetch(i, &e))
            continue;
        uint32_t j = listed_count++;
        for (; j && before(&e, &listed[j - 1]); j--) {
            listed[j] = listed[j - 1];
            core_index[j] = core_index[j - 1];
        }
        listed[j] = e;
        core_index[j] = (uint8_t)i;
    }
    for (uint32_t c = 0; c < CATEGORIES; c++)
        categories[c].first = categories[c].count = 0;
    for (uint32_t i = 0; i < listed_count; i++) {
        struct category *c = &categories[row_of(&listed[i])];
        if (!c->count)
            c->first = i;
        c->count++;
    }
    put_text(put_number(meter, meter + sizeof meter, listed_count),
             meter + sizeof meter, " Installed");
}

/* A row's state into `out`: "On", or what keeps it from running. */
static const char *state_text(const struct reprise_extension *e, char *out,
                              const char *end)
{
    const char *text;
    switch (e->state) {
    case REPRISE_EXTENSION_RUNNING:
        text = "On";
        break;
    case REPRISE_EXTENSION_CONFLICT:
        text = "Conflict";
        break;
    case REPRISE_EXTENSION_NO_LIBRARY:
        put_text(put_text(out, end, "Needs "), end,
                 e->library ? e->library : "library");
        return out;
    case REPRISE_EXTENSION_LIBRARY_SYMBOL:
        put_text(put_text(out, end, "Needs a newer "), end,
                 e->library ? e->library : "library");
        return out;
    case REPRISE_EXTENSION_NO_MEMORY:
        text = "No memory";
        break;
    case REPRISE_EXTENSION_SITE_MISMATCH:
        text = "Site mismatch";
        break;
    case REPRISE_EXTENSION_CRASHED:
        text = "Off after crash";
        break;
    case REPRISE_EXTENSION_INCOMPATIBLE:
        text = "Incompatible";
        break;
    case REPRISE_EXTENSION_TOO_NEW:
        text = "Needs update";
        break;
    case REPRISE_EXTENSION_UNREADABLE:
        text = "Unreadable";
        break;
    case REPRISE_EXTENSION_DUPLICATE:
        text = "Duplicate";
        break;
    default:
        text = "Failed";
    }
    put_text(out, end, text);
    return out;
}

/* A category row's detail and its pane: the entries running, "3 Active". */
static void update_category_meter(uint32_t which)
{
    struct category *c = &categories[which];
    uint32_t count = 0;
    for (uint32_t i = 0; i < c->count; i++)
        count += running(&listed[c->first + i]);
    char *end = c->meter + sizeof c->meter;
    put_text(put_number(c->meter, end, count), end, " Active");
}

/* An entry's row: its label, and its state with the memory a running
 * extension holds at the draw: "On, 6.0 KB". */
static const char *entry_row(uint32_t index, const char **detail)
{
    struct reprise_extension e;
    if (!fetch(core_index[index], &e))
        e = listed[index];
    char *end = line + sizeof line;
    state_text(&e, line, end);
    if (running(&e)) {
        char *out = line;
        while (*out)
            out++;
        put_size(put_text(out, end, ", "), end, e.live);
    }
    *detail = line;
    return label(&listed[index]);
}

static void open_page(uint32_t index)
{
    if (index >= listed_count)
        return;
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
    if (!reprise_extension_count || !reprise_extension || !reprise_extension_library)
        return 0; /* the screen's empty text names what is missing */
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
        return "Usage";
    }
    if (index >= list_row_count) {
        *detail = NULL;
        return "";
    }
    update_category_meter(list_rows[index]);
    *detail = categories[list_rows[index]].meter;
    return categories[list_rows[index]].label;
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
    }
CATEGORY_ROWS(CATEGORY_LIST)

/* The page. The status bar names the extension; below it the version and
 * author with the stability unless stable, the manifest's note when it has
 * one, the description and what keeps it from running. Rows close the page,
 * as on Settings > About: the libraries it uses or the extensions using it,
 * its file and, while it runs, its memory. A refused file's page says why the
 * core refused it above its File row. Select does nothing and Menu goes
 * back. */

/* The rows end at the bottom of the canvas. */
#define TOP 10
#define LEFT 10
#define ROWS_FROM_BOTTOM(count) ((count) * RV_GFX_ROW_HEIGHT)
#define PARAGRAPH_SPACING 3 /* between the lines of rv_gfx.paragraph */
#define ROW_TEXT_LEFT 8     /* where rv_gfx.row starts a label and ends a value */
#define PROBLEM 0xffc0392bu

/* What keeps an extension from running, or NULL. */
static const char *problem(const struct reprise_extension *e, char *out,
                           const char *end)
{
    switch (e->state) {
    case REPRISE_EXTENSION_RUNNING:
        return NULL;
    case REPRISE_EXTENSION_CONFLICT:
        put_text(put_text(out, end, "Conflicts with "), end,
                 e->holder ? e->holder : "RepriseOS");
        return out;
    case REPRISE_EXTENSION_NO_LIBRARY:
        put_text(put_text(put_text(out, end, "Needs the "), end,
                          e->library ? e->library : "missing"),
                 end, " library");
        return out;
    case REPRISE_EXTENSION_LIBRARY_SYMBOL:
        put_text(put_text(put_text(out, end, "Needs a newer "), end,
                          e->library ? e->library : "missing"),
                 end, " library");
        return out;
    case REPRISE_EXTENSION_NO_MEMORY:
        return "Not enough memory to run";
    case REPRISE_EXTENSION_SITE_MISMATCH:
        return "Not made for this firmware";
    case REPRISE_EXTENSION_CRASHED:
        return "Turned off after a crash";
    default:
        return "Could not be loaded";
    }
}

/* What a refused file's page says under its state. */
static const char *refusal(const struct reprise_extension *e)
{
    switch (e->state) {
    case REPRISE_EXTENSION_INCOMPATIBLE:
        return "Install a version of this extension made for this RepriseOS version.";
    case REPRISE_EXTENSION_TOO_NEW:
        return "This extension needs a newer RepriseOS.";
    case REPRISE_EXTENSION_DUPLICATE:
        return "Another file has the same id. Keep one of them.";
    case REPRISE_EXTENSION_NO_MEMORY:
        return "There was too little memory to read this extension.";
    default:
        return "This extension could not be read. Copy it to the iPod again.";
    }
}

/* Whether a running library with id `id` is installed. */
static int library_running(const char *id)
{
    for (uint32_t i = 0; i < listed_count; i++)
        if (running(&listed[i]) && same(listed[i].id, id))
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
    for (uint32_t n = 0; (id = (reprise_extension_library)(index, n, &optional)); n++) {
        if (same(id, "reprise") || (optional && !library_running(id)))
            continue;
        at = put_text(at, end, (*count)++ ? ", " : "");
        at = put_text(at, end, id);
    }
}

/* The extensions whose manifest lists `library`, by name; their count in
 * *count. */
static void users_text(const struct reprise_extension *library, char *out,
                       const char *end, uint32_t *count)
{
    char *at = put_text(out, end, "");
    *count = 0;
    for (uint32_t i = 0; i < listed_count; i++) {
        const char *id;
        for (uint32_t n = 0; (id = (reprise_extension_library)(core_index[i], n, NULL));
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
                           uint32_t count, const char *one, const char *many, char *out,
                           const char *end)
{
    int room = width - 2 * ROW_TEXT_LEFT - rv_gfx_measure(RV_FONT_TITLE, label) - 12;
    if (rv_gfx_measure(RV_FONT_TITLE, names) <= room)
        return names;
    put_text(put_text(put_number(out, end, count), end, " "), end,
             count == 1 ? one : many);
    return out;
}

struct page_row {
    const char *label, *value;
};

/* `count` rows from `y` down, each under a line in the separator colour. */
static void draw_rows(int width, int y, const struct page_row *rows, int count)
{
    rv_color line = rv_gfx_color(RV_COLOR_SEPARATOR);
    for (int i = 0; i < count; i++, y += RV_GFX_ROW_HEIGHT) {
        struct rv_rect rule = {0, (int16_t)y, (int16_t)width, 1};
        rv_gfx_fill(&rule, line);
        rv_gfx_row(y, width, rows[i].label, rows[i].value, 0);
    }
}

/* Alpha and beta as a pill in the stock highlight blue or the capacity bar's
 * orange, right-aligned on the text line at `y`, its label on the same
 * baseline. The box leaves 2 px above and below the capitals: the font leaves
 * 1 px above them and the descender space below, so it starts 1 px above the
 * line and is the line height less 1 px tall. Returns the y below it, or `y`
 * when stable or unset; *left is the x the text before it ends at. */
static int stability_pill(int width, int y, uint8_t stability, int *left)
{
    static const char *const names[] = {NULL, "Alpha", "Beta", NULL};
    const char *name = names[stability & 3];
    *left = width - LEFT;
    if (!name)
        return y;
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
    rv_gfx_fill(&all, rv_gfx_color(RV_COLOR_BACKGROUND));
    if (page >= listed_count)
        return;
    struct reprise_extension e;
    if (!fetch(core_index[page], &e))
        e = listed[page];
    char text[72], names[128], counted[24], memory[40];
    int step = rv_gfx_line_height(RV_FONT_TEXT) + PARAGRAPH_SPACING;
    int across = width - 2 * LEFT;
    struct page_row rows[3];
    int count = 0;

    if (!refused(&e)) {
        uint32_t n;
        int library = is_library(&e);
        if (library)
            users_text(&e, names, names + sizeof names, &n);
        else
            uses_text(core_index[page], names, names + sizeof names, &n);
        const char *label = library ? "Used by" : "Uses";
        if (library || n)
            rows[count++] = (struct page_row){
                label,
                n ? fitting(width, label, names, n, library ? "Extension" : "Library",
                            library ? "Extensions" : "Libraries", counted,
                            counted + sizeof counted)
                  : "None"};
    }
    rows[count++] = (struct page_row){"File", file_name(&e)};
    if (running(&e)) {
        char *out = put_size(memory, memory + sizeof memory, e.live);
        put_size(put_text(out, memory + sizeof memory, ", peak "),
                 memory + sizeof memory, e.peak);
        rows[count++] = (struct page_row){"Memory", memory};
    }
    int top = height - ROWS_FROM_BOTTOM(count);
    draw_rows(width, top, rows, count);

    if (refused(&e)) {
        rv_gfx_text(LEFT, TOP, RV_FONT_TITLE, rv_gfx_color(RV_COLOR_TEXT),
                    state_text(&e, text, text + sizeof text));
        int y = TOP + rv_gfx_line_height(RV_FONT_TITLE) + 10;
        int room = top - y - 10;
        rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT,
                         rv_gfx_color(RV_COLOR_PARAGRAPH), refusal(&e),
                         room > 0 ? (uint32_t)(room / step) : 0);
        return;
    }

    int y = TOP;
    char *out = put_text(text, text + sizeof text, "Version ");
    out = put_text(out, text + sizeof text, *e.version ? e.version : "unknown");
    if (*e.author)
        put_text(put_text(out, text + sizeof text, " by "), text + sizeof text,
                 e.author);
    /* The version line wraps before the pill, at most onto a second line. */
    int left;
    int pill = stability_pill(width, y, e.stability, &left);
    y = rv_gfx_paragraph(LEFT, y, left - LEFT, RV_FONT_TITLE,
                         rv_gfx_color(RV_COLOR_TEXT), text, 2);
    if (y < pill)
        y = pill;
    if (*e.note)
        y = rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT, rv_gfx_color(RV_COLOR_DIM),
                             e.note, 1);
    y += 10;

    char reason[64];
    const char *why = problem(&e, reason, reason + sizeof reason);
    int room = top - y - 10;
    if (why)
        room -= rv_gfx_line_height(RV_FONT_TITLE);
    y = rv_gfx_paragraph(LEFT, y, across, RV_FONT_TEXT,
                         rv_gfx_color(RV_COLOR_PARAGRAPH), e.description,
                         room > 0 ? (uint32_t)(room / step) : 0);
    if (why)
        rv_gfx_text(LEFT, y, RV_FONT_TITLE, PROBLEM, why);
}

static int page_input(const struct rv_context *ctx, const struct rv_input *input)
{
    (void)ctx;
    return input->button == RV_BUTTON_CENTER &&
           (input->kind == RV_INPUT_PRESS || input->kind == RV_INPUT_RELEASE);
}

static void page_closed(const struct rv_context *ctx)
{
    (void)ctx;
    page = MAX_LISTED;
}

/* A category's screen, over its callbacks and meter. */
#define CATEGORY_SCREEN(name, category_, label_, screen_, empty_)                      \
    RV_SCREEN_DYNAMIC_LIST(                                                            \
        screen_, label_, name##_count, name##_row, .dynamic.select = name##_select,    \
        .dynamic.detail = RV_DETAIL_BELOW_SUBMENU, .dynamic.empty = empty_,            \
        .caption = categories[ROW_##name].meter, .bitmap = RV_BITMAP(screen_)),

static const struct rv_screen screens[] = {
    RV_SCREEN_DYNAMIC_LIST(
        "extensions", "Extensions", list_count, list_row, .dynamic.select = list_select,
        .dynamic.detail = RV_DETAIL_BELOW_SUBMENU, .dynamic.empty = "Update RepriseOS",
        .caption = meter, .bitmap = RV_BITMAP("extensions")),
    RV_SCREEN_CANVAS("extension", title, page_draw, page_input, .closed = page_closed),
    RV_SCREEN_CANVAS("usage", "Memory Usage", usage_draw, usage_input,
                     .canvas.background = RV_BACKGROUND_ABOUT),
    CATEGORY_ROWS(CATEGORY_SCREEN)};

static const struct rv_descriptor module = {
    .size = sizeof module,
    RV_SCREENS(screens),
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
