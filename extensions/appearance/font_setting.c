/* SPDX-License-Identifier: GPL-3.0-only */

/* The Font setting: its list, the font it asks for and the listener's own one. The
 * fonts module opens fonts, the folder module reads the font folder. */

#include "ext.h"
#include "fonts.h"
#include "look.h"
#include "osos-2.0.5.h"
#include "parts.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include <stddef.h>

/* The folder waits for the screen to slide in, as Apple lists about 60 files a
 * second. */
#define FOLDER_MS 500
#define LIST_KEPT_MS 2000

#define FONT_LABEL(id) RV_TEXT(font, id),
const rv_text_id font_labels[FONT_CHOICES] = {RV_TEXT(theme), RV_TEXT(font, helvetica),
                                              RVT_FONT_FAMILIES(FONT_LABEL)
                                                  /* fonts_label names these */
                                                  [FONT_OWN... FONT_CHOICES - 1] =
                                                      RV_TEXT(font, label)};
#define FONT_SOURCE(id) "@" #id,
const char *const font_bundled[FONT_BUNDLED] = {RVT_FONT_FAMILIES(FONT_SOURCE)};

/* The Font setting before a change. */
static int chosen;

/* The chosen font as its setting holds it: the family's name, NUL and the
 * source, NUL. */
static char own_name[RVT_NAME_BYTES];
static char own_source[FONT_SOURCE_BYTES];
_Static_assert(sizeof own_name + sizeof own_source <= 255, "fits a setting");

static int listing;              /* the folder is being read, or was */
static struct rv_timer *opening; /* the opened screen slides in */
static struct rv_timer *going;   /* the closed screen's list waits to go */

/* The fonts that draw */

static const struct fonts_service *fonts_part(void)
{
    return part(FONTS_MODULE, 0);
}

int fonts_ready(const char *id)
{
    int in_theme = id[0] && id[0] != '@' && id[0] != '/';
    return !id[0] || ((!in_theme || themed_load()) && part(FONTS_MODULE, 1));
}

void fonts_use(const char *id)
{
    const struct fonts_service *fonts = fonts_part();
    if (fonts)
        fonts->use(id);
}

int fonts_drawn(const char *id)
{
    const struct fonts_service *fonts = fonts_part();
    return fonts ? fonts->drawn(id) : !id[0];
}

int fonts_streamed(void)
{
    const struct fonts_service *fonts = fonts_part();
    return fonts && fonts->streamed();
}

int fonts_settled(void)
{
    void *model = UI_GetSelectionModel();
    const void *fonts = (const void *)FontCache_Instance[2];
    int open = 0;
    if (!fonts || !RV_FIELD(fonts, Array_count, uint32_t))
        return 1;
    for (int slot = 0; slot < 3; slot++)
        open |= FontFile_slots[slot] != NULL;
    return open && (!model || SelectionModel_GlyphsReady(model));
}

int fonts_file(const char *path)
{
    static const char *const files[FONT_COUNT] = {"Helvetica.ttf", "HelveticaBold.ttf"};
    const char *name = path;
    for (const char *c = path; *c; c++)
        if (*c == ':' || *c == '/')
            name = c + 1;
    for (int f = 0; f < FONT_COUNT; f++)
        if (!strcmp(name, files[f]))
            return f;
    return -1;
}

/* The source for the Font setting, `theme` while it is on Theme. */
static const char *source(const char *theme)
{
    uint32_t value = (uint32_t)rv_setting_get_int(self, KEY_FONT);
    if (value == FONT_THEME)
        return theme;
    if (value == FONT_OWN)
        return own_source;
    value -= FONT_FIRST_BUNDLED;
    return value < FONT_BUNDLED ? font_bundled[value] : "";
}

void fonts_boot(void)
{
    const char *wanted = source("");
    if (fonts_ready(wanted))
        fonts_use(wanted);
}

const char *fonts_wanted(void)
{
    const struct look *active = look_active();
    return source(active->fonts & 1u << FONT_REGULAR ? active->id : "");
}

/* The chosen font of the folder */

static const struct folder_service *folder_part(void)
{
    return part(FOLDER_MODULE, 0);
}

/* The chosen font into its setting; 0 when that fails. */
static int own_store(void)
{
    uint8_t data[sizeof own_name + sizeof own_source];
    uint32_t name = (uint32_t)strlen(own_name) + 1;
    uint32_t bytes = (uint32_t)strlen(own_source) + 1;
    if (!own_source[0])
        return rv_setting_write(self, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, "", 0) ==
               RV_OK;
    memcpy(data, own_name, name);
    memcpy(data + name, own_source, bytes);
    return rv_setting_write(self, KEY_FONT_FILES, RV_SETTING_TYPE_BLOB, data,
                            name + bytes) == RV_OK;
}

void font_own_load(void)
{
    char data[sizeof own_name + sizeof own_source + 1];
    memset(own_name, 0, sizeof own_name);
    memset(own_source, 0, sizeof own_source);
    memset(data, 0, sizeof data);
    rv_setting_read(self, KEY_FONT_FILES, data, sizeof data - 1);
    size_t name = strlen(data);
    if (!name || name >= sizeof own_name || data[name + 1] != '/' ||
        strlen(data + name + 1) >= sizeof own_source)
        return;
    memcpy(own_name, data, name);
    memcpy(own_source, data + name + 1, strlen(data + name + 1));
}

/* The list marks the chosen font; a bold file that came since is drawn. */
static void own_find(void)
{
    char found[FONT_SOURCE_BYTES];
    const struct folder_service *folder = folder_part();
    if (!folder || !folder->find(own_source, found))
        return;
    memcpy(own_source, found, sizeof own_source);
    own_store();
    look_font();
}

/* Keeps the listed font `at` as the chosen one; 0 when it cannot be used or kept. */
static int own_choose(uint32_t at)
{
    const struct folder_service *folder = folder_part();
    if (!folder || !folder->choose(at, own_name, own_source))
        return 0;
    if (own_store())
        return 1;
    /* The setting still has the font before. */
    font_own_load();
    own_find();
    return 0;
}

static void own_forget(void)
{
    if (own_source[0]) {
        memset(own_name, 0, sizeof own_name);
        memset(own_source, 0, sizeof own_source);
        own_store();
    }
    own_find();
}

void fonts_chosen(void)
{
    int asked = rv_setting_get_int(self, KEY_FONT), value = asked;
    if (value > FONT_OWN)
        value = own_choose((uint32_t)value - FONT_FOUND) ? FONT_OWN : chosen;
    if (value == FONT_OWN && !own_source[0])
        value = FONT_THEME;
    if (value != FONT_OWN)
        own_forget();
    chosen = value;
    if (value != asked)
        rv_setting_set_int(self, KEY_FONT, value);
}

/* The Font screen */

/* The family of value `value` from FONT_OWN on, NULL for one without a font. */
static const char *family_of(uint32_t value, int *usable)
{
    const struct folder_service *folder = folder_part();
    *usable = value == FONT_OWN;
    if (value == FONT_OWN)
        return own_source[0] ? own_name : NULL;
    return folder ? folder->name(value - FONT_FOUND, usable) : NULL;
}

const char *fonts_label(const struct rv_context *ctx, uint32_t value)
{
    int usable;
    (void)ctx;
    if (value < FONT_OWN)
        return NULL;
    const char *family = family_of(value, &usable);
    return family ? family : "";
}

int fonts_available(const struct rv_context *ctx, uint32_t value)
{
    int usable;
    (void)ctx;
    return value < FONT_OWN || family_of(value, &usable);
}

/* The font Theme draws: the one of the theme on the screen, or Helvetica. Its
 * file is read once for each theme. */
static const char *theme_draws(void)
{
    static char name[RVT_NAME_BYTES];
    static uint32_t crc; /* the header checksum of the theme `name` is from */
    const struct look *active = look_active();
    if (!(active->fonts & 1u << FONT_REGULAR))
        return rv_text(self, RV_TEXT(font, helvetica));
    if (crc != active->header_crc) {
        const char *family = NULL;
        int listed = folder_part() != NULL;
        const struct folder_service *folder = part(FOLDER_MODULE, 1);
        if (!folder)
            return rv_text(self, RV_TEXT(font, of_theme));
        crc = active->header_crc;
        if (!folder->theme_font_name(active->id, name, &family))
            name[0] = 0;
        for (uint32_t i = 0; family && i < FONT_BUNDLED; i++)
            if (font_bundled[i] == family)
                rv_copy_utf8(name, sizeof name,
                             rv_text(self, font_labels[FONT_FIRST_BUNDLED + i]));
        if (!listed)
            rv_module_unload(self, FOLDER_MODULE);
    }
    return name[0] ? name : rv_text(self, RV_TEXT(font, of_theme));
}

/* The font asked for and what stands in its way. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value)
{
    (void)ctx;
    const struct fonts_service *fonts = fonts_part();
    const char *problem = look_problem(PANE_FONT);
    if (problem)
        return problem;
    /* A choice that waits for its switch has opened no font yet. */
    if (fonts && value == (uint32_t)rv_setting_get_int(self, KEY_FONT) &&
        fonts->missing(fonts_wanted()))
        return rv_text(self, value == FONT_OWN ? RV_TEXT(problem, font_unavailable)
                                               : RV_TEXT(problem, load_font));
    if (value >= FONT_OWN) {
        int usable;
        return rv_text(self, family_of(value, &usable) && usable
                                 ? RV_TEXT(font, from_folder)
                                 : RV_TEXT(font, unusable));
    }
    if (value == FONT_THEME)
        return theme_draws();
    return rv_text(self, value == FONT_HELVETICA ? RV_TEXT(font, apple)
                                                 : RV_TEXT(font, bundled));
}

/* The list goes, and the folder module with it: nothing of it runs then. */
void font_folder_drop(void)
{
    const struct folder_service *folder = folder_part();
    rv_timer_cancel(self, &going);
    rv_timer_cancel(self, &opening);
    listing = 0;
    part_return(FONTS_MODULE);
    if (!folder)
        return;
    folder->drop();
    rv_module_unload(self, FOLDER_MODULE);
}

static void folder_listed(void)
{
    own_find();
    rv_ui_refresh(self, "font");
}

static void folder_open(void *arg)
{
    (void)arg;
    opening = NULL;
    const struct folder_service *folder =
        folder_has_files(FONT_FOLDER) ? part(FOLDER_MODULE, 1) : NULL;
    /* The disk runs now. A font chosen here finds its module there. */
    part_borrow(FONTS_MODULE);
    if (folder)
        folder->read(folder_listed);
}

static void idle(void *arg)
{
    (void)arg;
    going = NULL;
    font_folder_drop();
}

void font_folder_opened(const struct rv_context *ctx)
{
    (void)ctx;
    rv_timer_cancel(self, &going);
    if (!listing)
        opening = rv_timer_start(self, FOLDER_MS, 0, folder_open, NULL);
    listing = 1;
}

void font_folder_restart(void)
{
    int open = listing && !going;
    font_folder_drop();
    if (open)
        font_folder_opened(NULL);
}

void font_folder_closed(const struct rv_context *ctx)
{
    (void)ctx;
    if (!going)
        going = rv_timer_start(self, LIST_KEPT_MS, 0, idle, NULL);
}
