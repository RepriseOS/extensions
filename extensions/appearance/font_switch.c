/* SPDX-License-Identifier: GPL-3.0-only */

/* Another font file behind Apple's fonts while they are in use. Every
 * scalable font on Helvetica.ttf or HelveticaBold.ttf notes the characters
 * it has built and those of its permanent map, and closes; once every font
 * of a path is closed its face closes. Its strikes and its map go, as they
 * hold the closed face's glyph indices. ScalableFont_Init then opens the
 * font on the other file, sets its metrics again and keeps its glyph cache.
 * The characters build again in strikes of the kinds they came from, and
 * the CJK fonts build what the new font sends them. The
 * cached text widths and heights are dropped and the views load again.
 *
 * The work takes seconds, so it runs in steps: fonts_step does one and
 * returns. Closing and opening the fonts is one step that cannot be split. A font
 * without its letters draws nothing, so that step also builds the fonts of the status
 * bar and of the page's text: the battery, the clock, the spinner and the progress bar draw
 * them again at any time.
 * Close purges strikes without the glyph cache's lock: this runs on the UI
 * task. */

#include "switch.h"
#include "ext.h"
#include "fonts.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "text_views.h"
#include <stddef.h>

/* The strikes a font is rebuilt with, in build order. */
enum { KEPT_PERMANENT, KEPT_APPEND, KEPT_NORMAL, KEPT_COUNT };

static const uint32_t kept_kind[KEPT_COUNT] = {
    GlyphStrikeKind_Permanent, GlyphStrikeKind_Append, GlyphStrikeKind_Normal};

struct characters {
    uint16_t *items;
    uint32_t count, capacity;
};

/* A font being reopened: the characters of each strike kind it had, and
 * while collecting, the glyph indices its Append and other strikes hold. */
struct reopen {
    void *font;
    int file;
    uint32_t permanent; /* the characters of its permanent map */
    struct characters kept[KEPT_COUNT];
    uint32_t marked[KEPT_COUNT]; /* glyph indices of the kind */
    uint32_t *glyphs[KEPT_COUNT], glyph_limit;
};

static void *array_at(void *array, uint32_t index)
{
    void *item = NULL;
    Array_GetAt(array, (int)index, &item);
    return item;
}

/* The scalable font of scaled font entry `entry` on a Helvetica file, its
 * file in `*file`, else NULL. */
static void *helvetica_font(void *entry, int *file)
{
    void *font = entry ? RV_FIELD(entry, ScaledFontEntry_font, void *) : NULL;
    const char *path =
        entry ? RV_FIELD(entry, ScaledFontEntry_path, const char *) : NULL;
    if (!font || *(void *const *)font != (void *)ScalableFont_vtable || !path)
        return NULL;
    *file = main_module->fonts_file(path);
    return *file >= 0 ? font : NULL;
}

/* Calls `mark` with each glyph index in the strikes of open font `r->font`
 * but its permanent ones, the transient strike counted as normal. */
static void strike_glyphs(struct reopen *r,
                          void (*mark)(struct reopen *, int, uint32_t))
{
    void *cache = RV_FIELD(r->font, ScalableFont_glyph_cache, void *);
    if (!cache || !RV_FIELD(r->font, ScalableFont_open, uint8_t))
        return;
    void *strikes = (uint8_t *)cache + GlyphCache_strikes;
    uint32_t count = RV_FIELD(strikes, Array_count, uint32_t);
    for (uint32_t i = 0; i <= count; i++) {
        void *strike = i < count ? array_at(strikes, i)
                                 : RV_FIELD(cache, GlyphCache_transient, void *);
        uint32_t kind = strike ? RV_FIELD(strike, GlyphStrike_kind, uint8_t) : 0;
        if (!strike || kind == GlyphStrikeKind_Permanent)
            continue;
        int kept = kind == GlyphStrikeKind_Append ? KEPT_APPEND : KEPT_NORMAL;
        uint32_t first = RV_FIELD(strike, GlyphStrike_first, uint16_t);
        uint32_t last = RV_FIELD(strike, GlyphStrike_last, uint16_t);
        const uint16_t *map = RV_FIELD(strike, GlyphStrike_map, const uint16_t *);
        for (uint32_t g = first; map && g <= last; g++)
            if (map[g - first] != 0xffff)
                mark(r, kept, g);
    }
}

static void glyph_limit(struct reopen *r, int kept, uint32_t glyph)
{
    (void)kept;
    if (glyph >= r->glyph_limit)
        r->glyph_limit = glyph + 1;
}

static void glyph_mark(struct reopen *r, int kept, uint32_t glyph)
{
    r->glyphs[kept][glyph >> 5] |= 1u << (glyph & 31);
    r->marked[kept]++;
}

static void glyph_count(struct reopen *r, int kept, uint32_t glyph)
{
    (void)glyph;
    r->marked[kept]++;
}

static int glyph_has(const struct reopen *r, int kept, uint32_t glyph)
{
    return glyph < r->glyph_limit && r->glyphs[kept][glyph >> 5] & 1u << (glyph & 31);
}

/* Room for `capacity` characters in `list`; 0 without memory. */
static int characters_reserve(struct characters *list, uint32_t capacity)
{
    uint16_t *items;
    if (capacity <= list->capacity)
        return 1;
    if (!(items = rv_alloc(self, capacity * sizeof *items)))
        return 0;
    if (list->items) {
        memcpy(items, list->items, list->count * sizeof *items);
        rv_free(self, list->items);
    }
    list->items = items;
    list->capacity = capacity;
    return 1;
}

static int characters_add(struct characters *list, uint16_t character)
{
    if (list->count == list->capacity &&
        !characters_reserve(list, 2 * list->capacity + 8))
        return 0;
    list->items[list->count++] = character;
    return 1;
}

/* `r`'s permanent characters, from its permanent map, and the glyph indices
 * its Append and other strikes hold. 0 without memory. */
static int collect_start(struct reopen *r)
{
    const uint16_t *map =
        RV_FIELD(r->font, ScalableFont_permanent_map, const uint16_t *);
    uint32_t mapped =
        map ? RV_FIELD(r->font, ScalableFont_permanent_count, uint32_t) : 0;
    uint32_t words = 0;
    r->permanent = mapped;
    strike_glyphs(r, glyph_limit);
    words = (r->glyph_limit + 31) / 32;
    for (int k = KEPT_APPEND; words && k < KEPT_COUNT; k++) {
        if (!(r->glyphs[k] = rv_alloc(self, words * 4)))
            return 0;
        memset(r->glyphs[k], 0, words * 4);
    }
    if (words)
        strike_glyphs(r, glyph_mark);
    /* One character per glyph mostly; a list that fills grows. */
    for (int k = KEPT_APPEND; k < KEPT_COUNT; k++)
        if (!characters_reserve(&r->kept[k], r->marked[k]))
            return 0;
    if (!characters_reserve(&r->kept[KEPT_PERMANENT], mapped))
        return 0;
    for (uint32_t i = 0; i < mapped; i++)
        r->kept[KEPT_PERMANENT].items[r->kept[KEPT_PERMANENT].count++] = map[2 * i];
    return 1;
}

/* An open font of file `file`, else NULL. */
static void *file_font(const struct reopen *fonts, uint32_t n, int file)
{
    for (uint32_t i = 0; i < n; i++)
        if (fonts[i].file == file &&
            RV_FIELD(fonts[i].font, ScalableFont_open, uint8_t))
            return fonts[i].font;
    return NULL;
}

/* Every character from `from` to `to` whose glyph a font of file `file` has built joins
 * that font's list of the strike kind that held it. The glyph index of a
 * character is the same in every font of a file: one font's
 * Font_glyph_index_method answers for all, extensions' slot hooks included.
 * The BitSet a build takes ends below U+FFFF. */
static int collect_file(struct reopen *fonts, uint32_t n, int file, uint32_t from,
                        uint32_t to)
{
    void *font = file_font(fonts, n, file);
    uint32_t (*index)(void *, uint32_t) =
        font ? RV_METHOD(font, Font_glyph_index_method, uint32_t (*)(void *, uint32_t))
             : NULL;
    int ok = 1;
    for (uint32_t c = from; index && c < to; c++) {
        uint32_t glyph = index(font, c);
        for (uint32_t i = 0; glyph && i < n; i++) {
            struct reopen *r = &fonts[i];
            for (int k = KEPT_APPEND; r->file == file && k < KEPT_COUNT; k++)
                if (glyph_has(r, k, glyph) && !characters_add(&r->kept[k], (uint16_t)c))
                    ok = 0;
        }
    }
    return ok;
}

/* The strikes and the permanent map of closed font `font` go. */
static void forget(void *font)
{
    void *cache = RV_FIELD(font, ScalableFont_glyph_cache, void *);
    void **map = &RV_FIELD(font, ScalableFont_permanent_map, void *);
    if (cache) {
        void *strikes = (uint8_t *)cache + GlyphCache_strikes;
        for (uint32_t i = 0; i < RV_FIELD(strikes, Array_count, uint32_t); i++) {
            void *strike = array_at(strikes, i);
            if (strike)
                RV_FIELD(strike, GlyphStrike_kind, uint8_t) = GlyphStrikeKind_Normal;
        }
        GlyphCache_PurgeStrikes(cache);
        void **transient = &RV_FIELD(cache, GlyphCache_transient, void *);
        if (*transient)
            GlyphCache_FreeStrike(cache, *transient);
        *transient = NULL;
    }
    if (*map)
        Heap_FreeWithTag(*map, HeapTag_GlyphCache);
    *map = NULL;
    RV_FIELD(font, ScalableFont_permanent_count, uint32_t) = 0;
}

/* The change that runs. */
enum phase { IDLE, COLLECT, SCAN, REOPEN, BUILD, SHOW };

static struct job {
    enum phase phase;
    char id[FONT_SOURCE_BYTES];
    int forced; /* for unload: Helvetica, whatever could not be noted */
    int ok, tries;
    struct reopen *fonts;
    uint32_t count;
    int file;                /* being scanned */
    uint32_t at;             /* its next character; then the next font to build */
    int kind;                /* the next strike of that font */
    uint32_t letters, built; /* noted characters */
} job;

/* The characters of `list` built into `font` as a strike of `kind`. */
static void build(void *font, const struct characters *list, uint32_t kind)
{
    uint32_t built = 0;
    if (!list->count)
        return;
    job.built += list->count;
    void *set = RV_METHOD(font, Font_glyph_set_method, void *(*)(void *))(font);
    if (!set)
        return;
    for (uint32_t i = 0; i < list->count; i++)
        BitSet_Set(set, list->items[i], 1);
    RV_METHOD(font, Font_build_glyphs_method,
              int (*)(void *, uint32_t, uint32_t *))(font, kind, &built);
}

/* Frees what collecting `fonts` allocated. */
static void collected_free(struct reopen *fonts, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < KEPT_COUNT; k++) {
            if (fonts[i].kept[k].items)
                rv_free(self, fonts[i].kept[k].items);
            if (fonts[i].glyphs[k])
                rv_free(self, fonts[i].glyphs[k]);
        }
    if (fonts)
        rv_free(self, fonts);
}

/* The `total` entries' Helvetica fonts reopened on the fonts of source `id`,
 * "" for Helvetica, without a glyph; 0 when one did not open. Every font of a
 * path closes before any reopens. A font that failed to open can hold its file
 * with ScalableFont_open at 0, and closing a closed font does nothing: all
 * close. */
static int reopen_on(void *entries, uint32_t total, const char *id)
{
    void *entry, *font;
    int ok = 1, file;
    for (uint32_t i = 0; i < total; i++)
        if ((font = helvetica_font(array_at(entries, i), &file)))
            RV_METHOD(font, Font_close_method, void (*)(void *))(font);
    for (uint32_t i = 0; i < total; i++)
        if ((font = helvetica_font(array_at(entries, i), &file)))
            forget(font);
    main_module->fonts_use(id);
    for (uint32_t i = 0; i < total; i++) {
        if (!(font = helvetica_font(entry = array_at(entries, i), &file)))
            continue;
        ScalableFont_Init(font, entry);
        if (RV_FIELD(font, ScalableFont_open, uint8_t) != 1)
            ok = 0;
    }
    return ok;
}

/* Characters looked up in a step. */
#define SCAN_STEP 0x2000
/* Text can be built between the steps. After as many new starts the fonts reopen on what
 * was noted. */
#define TRIES 3

static void *font_entries(uint32_t *total)
{
    void *entries = (void *)FontCache_Instance[2];
    *total = entries ? RV_FIELD(entries, Array_count, uint32_t) : 0;
    return entries;
}

static void job_free(void)
{
    collected_free(job.fonts, job.count);
    job.fonts = NULL;
    job.count = 0;
}

static void collect_all(void)
{
    uint32_t total;
    void *entries = font_entries(&total), *font;
    int file;
    job.fonts = total ? rv_alloc(self, total * sizeof *job.fonts) : NULL;
    job.ok = !total || job.fonts;
    for (uint32_t i = 0; job.fonts && i < total; i++) {
        if (!(font = helvetica_font(array_at(entries, i), &file)))
            continue;
        struct reopen *r = &job.fonts[job.count++];
        memset(r, 0, sizeof *r);
        r->font = font;
        r->file = file;
        if (!collect_start(r))
            job.ok = 0;
    }
}

/* Whether the fonts hold what they did when they were noted. */
static int unchanged(void)
{
    uint32_t total, n = 0;
    void *entries = font_entries(&total), *font;
    int file;
    for (uint32_t i = 0; i < total; i++) {
        if (!(font = helvetica_font(array_at(entries, i), &file)))
            continue;
        const struct reopen *was = &job.fonts[n++];
        struct reopen now;
        if (n > job.count || was->font != font)
            return 0;
        memset(&now, 0, sizeof now);
        now.font = font;
        strike_glyphs(&now, glyph_count);
        for (int k = KEPT_APPEND; k < KEPT_COUNT; k++)
            if (now.marked[k] != was->marked[k])
                return 0;
        if (RV_FIELD(font, ScalableFont_permanent_map, const void *) &&
            RV_FIELD(font, ScalableFont_permanent_count, uint32_t) != was->permanent)
            return 0;
    }
    return n == job.count;
}

static struct reopen *noted(const void *font)
{
    for (uint32_t i = 0; i < job.count; i++)
        if (job.fonts[i].font == font)
            return &job.fonts[i];
    return NULL;
}

static void build_all(struct reopen *r)
{
    for (int k = 0; k < KEPT_COUNT; k++) {
        build(r->font, &r->kept[k], kept_kind[k]);
        r->kept[k].count = 0;
    }
}

/* The x of the edge between a menu and its preview. */
enum { MENU_WIDTH = 160 };

/* Builds the noted font of each text a full-width screen and its status bar show below
 * `view`. The menu under that screen and its preview count as visible too:
 * their texts end or start at the edge between them. */
static void text_fonts(void *view)
{
    void *const *vtable = *(void *const *const *)view;
    if (!(RV_FIELD(view, View_flags, uint32_t) & ViewFlags_Visible))
        return;
    if (vtable == (void *const *)SelectedRowTextView_vtable ||
        vtable == (void *const *)TextView_vtable) {
        const int32_t *bounds = &RV_FIELD(view, View_bounds, int32_t); /* top, left, */
        const char *text =
            RV_FIELD(view, TextView_text, const char *); /* bottom, right */
        struct reopen *r = noted(
            RV_FIELD(view, TextView_context + GraphicsContext_font, const void *));
        if (r && text && text[0] && bounds[1] < MENU_WIDTH && bounds[3] > MENU_WIDTH)
            build_all(r);
    }
    if (vtable[View_find_view_method / 4] != (void *)View_FindViewById)
        return;
    void **children = RV_FIELD(view, View_child_items, void **);
    for (uint32_t i = 0; children && i < RV_FIELD(view, View_child_count, uint32_t);
         i++)
        if (children[i])
            text_fonts(children[i]);
}

static void screen_fonts(void)
{
    void *root = UI_GetRootView();
    if (root)
        text_fonts(root);
}

/* The next strike of the fonts; 0 past the last. */
static int build_next(void)
{
    for (; job.at < job.count; job.at++, job.kind = 0) {
        const struct reopen *r = &job.fonts[job.at];
        while (job.kind < KEPT_COUNT) {
            int k = job.kind++;
            if (r->kept[k].count) {
                build(r->font, &r->kept[k], kept_kind[k]);
                return 1;
            }
        }
    }
    return 0;
}

/* The built letters on the screen. */
static void show(void)
{
    FontCache_BuildAllGlyphs(GlyphStrikeKind_Normal);
    memset(ListRow_TextHeights, 0, sizeof ListRow_TextHeights);
    void *root = UI_GetRootView();
    if (root) {
        text_views_forget(root);
        View_ReloadTree(root);
    }
}

static int job_end(int result)
{
    job_free();
    job.phase = IDLE;
    return result;
}

void fonts_begin(const char *id)
{
    memset(&job, 0, sizeof job);
    if (id)
        memcpy(job.id, id, strlen(id) + 1);
    job.forced = !id;
    job.phase = COLLECT;
}

static void reopen_all(void)
{
    uint32_t total;
    void *entries = font_entries(&total);
    if (reopen_on(entries, total, job.id))
        return;
    job.ok = 0;
    if (job.id[0])
        reopen_on(entries, total, "");
}

static void letters_count(void)
{
    job.letters = job.built = 0;
    for (uint32_t i = 0; i < job.count; i++)
        for (int k = 0; k < KEPT_COUNT; k++)
            job.letters += job.fonts[i].kept[k].count;
}

/* The part of the work before the letters build, in percent. */
#define SCAN_PERCENT 15

uint32_t fonts_percent(void)
{
    if (job.phase < SCAN)
        return 0;
    if (job.phase == SCAN)
        return SCAN_PERCENT * ((uint32_t)job.file * 0x10000 + job.at) /
               (FONT_COUNT * 0x10000);
    return SCAN_PERCENT +
           (job.letters ? (100 - SCAN_PERCENT) * job.built / job.letters : 0);
}

int fonts_step(void)
{
    switch (job.phase) {
    case COLLECT:
        collect_all();
        job.file = 0;
        job.at = 1;
        job.phase = SCAN;
        break;
    case SCAN:
        if (job.ok && job.file < FONT_COUNT) {
            uint32_t end = job.at + SCAN_STEP < 0xffff ? job.at + SCAN_STEP : 0xffff;
            job.ok = collect_file(job.fonts, job.count, job.file, job.at, end);
            job.at = end;
            if (end == 0xffff) {
                job.file++;
                job.at = 1;
            }
            break;
        }
        if (!job.ok && !job.forced)
            return job_end(FONTS_FAILED);
        job.phase = REOPEN;
        break;
    case REOPEN:
        if (job.ok && !job.forced && job.tries < TRIES && !unchanged()) {
            job.tries++;
            job_free();
            job.phase = COLLECT;
            break;
        }
        letters_count();
        reopen_all();
        /* At load no font is open on a Helvetica file yet: the next open takes the
         * file. */
        if (!job.count)
            return job_end(job.ok ? FONTS_DONE : FONTS_FAILED);
        screen_fonts();
        job.at = 0;
        job.kind = 0;
        job.phase = BUILD;
        break;
    case BUILD:
        if (!build_next())
            job.phase = SHOW;
        break;
    case SHOW:
        show();
        return job_end(job.ok ? FONTS_DONE : FONTS_FAILED);
    default:
        return FONTS_DONE;
    }
    return FONTS_MORE;
}

static int run(void)
{
    int result;
    while ((result = fonts_step()) >= FONTS_MORE) {
    }
    return result == FONTS_DONE;
}

int fonts_reopen(const char *id)
{
    /* Letters of a change that has reopened the fonts are noted here alone. */
    if (job.phase > REOPEN)
        run();
    job_free();
    fonts_begin(id);
    return run();
}
