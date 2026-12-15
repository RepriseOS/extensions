/* SPDX-License-Identifier: GPL-3.0-only */

/* Languages: rows after Apple's 21 in Settings > Language for the languages
 * of apple/<tag>.toml. Choosing one stores its base, an Apple language, as
 * Apple's preference. Apple keeps that bank selected, with its dates and
 * sorting. The chosen language's strings sit in a bank of Apple's ROM format,
 * which the string lookup asks first. An id the file lacks falls through to
 * the base, then English. The bank is registered with Apple's string service
 * unselected, so Apple's glyph preload builds its characters. rv_language_set
 * moves the core and every extension to the language's pools. Apple's own
 * row of a language with a regional variant shows its region. A language
 * whose file names a script shows its row while the Scripts extension draws
 * that script. Various Artists draws in full in Apple's languages. */

#include "languages.h"
#include "../scripts/scripts.h"
#include "../shared/glyphs.h"
#include "service.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include <stddef.h>

#define APPLE_ROWS 21

enum { KEY_LOCALE = 1 }; /* the chosen language's locale, a string */

rv_extension_handle self;

/* The list holds Apple's relabelled rows first, then the added languages. */
static uint32_t first;
static int chosen = -1; /* the record of the language in use */
static uint32_t chosen_code;

/* A language's bank and image in Apple's heap. Apple's static text views keep
 * pointers into the image they were built from, so a bank once used stays
 * until reboot, also after the unload, and a second choice reuses it. */
struct kept {
    struct kept *next;
    uint32_t record; /* of languages_record */
    uint8_t bank[RESOURCE_BANK_BYTES];
    uint8_t image[]; /* 4-aligned: the header above is a multiple of 4 */
};
static struct kept *kept;
static void *bank; /* the chosen language's */

static void *service(void)
{
    return UI_GetResourceService();
}

static void *banks(void)
{
    return (uint8_t *)service() + BankResourceService_banks;
}

/* Apple's four-character code of a locale, "de_DE" -> 'deDE'. 0 for en_US,
 * whose strings are the UI bank's. */
static uint32_t code_of(const char *locale)
{
    if (locale[0] == 'e' && locale[1] == 'n' && locale[3] == 'U' && locale[4] == 'S')
        return 0;
    uint32_t n = 0;
    while (locale[n])
        n++;
    return (uint32_t)locale[0] << 24 | (uint32_t)locale[1] << 16 |
           (uint32_t)locale[n - 2] << 8 | (uint32_t)locale[n - 1];
}

static const uint8_t *apple_row(uint32_t row)
{
    return Settings_LanguageTable + row * SettingsLanguage_bytes;
}

/* The Apple row whose code is `code`; 0, English, when none is. */
static uint32_t row_of(uint32_t code)
{
    for (uint32_t row = 0; row < APPLE_ROWS; row++)
        if (RV_FIELD(apple_row(row), SettingsLanguage_code, uint32_t) == code)
            return row;
    return 0;
}

/* The bank of language `index`, registered unselected under its code. */
static int take(uint32_t index)
{
    uint32_t record = languages_record(index);
    struct kept *k = kept;
    while (k && k->record != record)
        k = k->next;
    if (!k) {
        uint32_t bytes;
        k = (struct kept *)languages_select(index, &bytes, sizeof *k);
        if (!k)
            return 0;
        ResourceBank_ConstructRom(k->bank, k->image, bytes);
        k->record = record;
        k->next = kept;
        kept = k;
    }
    if (rv_language_set(self, languages_get(index)->locale) != RV_OK)
        return 0;
    if (chosen >= 0)
        KeyedArray_Remove(banks(), chosen_code);
    chosen_code = code_of(languages_get(index)->locale);
    BankResourceService_RegisterBank(service(), chosen_code, k->bank, 0);
    bank = k->bank;
    chosen = (int)record;
    return 1;
}

/* Only a newly registered bank needs another pass. Finish it before the
 * views reload. A deferred pass races the background font builds at boot. */
static void preload_bank(void)
{
    void *model = UI_GetSelectionModel();
    if (model && SelectionModel_GlyphsReady(model))
        SelectionModel_StartGlyphPreload(model, 0);
}

/* Apple's date strings and views read their strings again, as after
 * Apple's own switch. */
static void reload(void)
{
    LanguageResourceService_SelectLanguage(
        service(), RV_FIELD(service(), BankResourceService_selected_code, uint32_t));
    void *root = UI_GetRootView();
    if (root)
        View_ReloadTree(root);
}

/* Back to Apple's languages, before Apple's views read again. */
static void drop(void)
{
    if (chosen < 0)
        return;
    KeyedArray_Remove(banks(), chosen_code);
    chosen = -1;
    bank = NULL;
    rv_language_set(self, NULL);
}

static void add_names(void *set)
{
    for (uint32_t n = 0; n < languages_count(); n++)
        BitSet_AddUtf8(set, languages_name(n));
}

/* The next character of UTF-8 `text`; UINT32_MAX for a broken sequence.
 * Glyph sets end at U+FFFF. */
static const char *next_char(const char *text, uint32_t *c)
{
    uint8_t lead = (uint8_t)*text++;
    *c = UINT32_MAX;
    if (lead < 0x80) {
        *c = lead;
        return text;
    }
    if (lead < 0xc0 || lead >= 0xf8)
        return text;
    int extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    uint32_t value = lead & (0x3fu >> extra);
    for (; extra; extra--, text++) {
        if (((uint8_t)*text & 0xc0) != 0x80)
            return text;
        value = value << 6 | ((uint8_t)*text & 0x3f);
    }
    *c = value;
    return text;
}

/* Font_built_glyph_method: the glyph index of a character a strike holds,
 * else 0. Text drawing draws only such glyphs: the font's, else a fallback
 * font's. */
static int built(void *font, uint32_t c)
{
    return RV_METHOD(font, Font_built_glyph_method, uint32_t (*)(void *, uint32_t))(font, c) != 0;
}

/* The font at `index` of `list`. The scaled fonts' list holds entries. The
 * fallback fonts' list holds the fonts. */
static void *font_at(void *list, uint32_t index, int scaled)
{
    void *item = NULL;
    if (!RV_METHOD(list, Array_get_method, int (*)(void *, int, void *))(list, (int)index, &item) ||
        !item)
        return NULL;
    return scaled ? RV_FIELD(item, ScaledFontEntry_font, void *) : item;
}

/* Whether any font has c built. FontCache_GetOpenFonts holds the fallback
 * fonts text drawing has opened: CJK16 and CJK11. Each joins on its first
 * fallback lookup. */
static int built_anywhere(uint32_t c)
{
    void *lists[2] = {(void *)FontCache_Instance[2], FontCache_GetOpenFonts()};
    for (int l = 0; l < 2; l++)
        for (uint32_t i = 0; lists[l] && i < RV_FIELD(lists[l], Array_count, uint32_t); i++) {
            void *font = font_at(lists[l], i, l == 0);
            if (font && built(font, c))
                return 1;
        }
    return 0;
}

enum { MISSING_MAX = 32 };

/* Apple's lists show Various Artists for a compilation. Apple adds its
 * characters to no glyph set. Its characters draw only when another string
 * put them in a set. The 々 of the Japanese text is in no other string. After
 * each glyph pass, each language switch and boot, every scaled font's set
 * gets the characters of the language's text that no font has built. Each
 * font builds them as an append strike. A character a scaled font lacks goes
 * to a fallback font. */
static void build_various_artists(void)
{
    void *list = (void *)FontCache_Instance[2];
    const char *text = ResourceService_GetString(service(), RES_MediaLists_VariousArtists_String);
    if (!list || !text)
        return;
    uint32_t missing[MISSING_MAX];
    uint32_t count = 0;
    while (*text && count < MISSING_MAX) {
        uint32_t c;
        text = next_char(text, &c);
        if (c > 0xffff || built_anywhere(c))
            continue;
        uint32_t m = 0;
        while (m < count && missing[m] != c)
            m++;
        if (m == count)
            missing[count++] = c;
    }
    if (!count)
        return;
    for (uint32_t i = 0; i < RV_FIELD(list, Array_count, uint32_t); i++) {
        void *font = font_at(list, i, 1);
        if (!font || !RV_METHOD(font, Font_uses_glyph_set_method, int (*)(void *))(font) ||
            !RV_METHOD(font, Font_open_method, int (*)(void *))(font))
            continue;
        void *set = RV_METHOD(font, Font_glyph_set_method, void *(*)(void *))(font);
        if (!set)
            continue;
        for (uint32_t m = 0; m < count; m++)
            BitSet_Set(set, missing[m], 1);
        uint32_t ignored = 0;
        RV_METHOD(font, Font_build_glyphs_method, int (*)(void *, uint32_t, uint32_t *))(
            font, GlyphStrikeKind_Append, &ignored);
    }
    FontCache_BuildAllGlyphs(GlyphStrikeKind_Append);
}

static int build_armed;

/* UI task. The build waits for a running pass to end. A build during a pass
 * would take the characters the pass has collected into the append strike. */
static void build_later(void *arg)
{
    if (arg)
        build_armed = 0;
    if (build_armed)
        return;
    void *model = UI_GetSelectionModel();
    if (model && !SelectionModel_GlyphsReady(model)) {
        build_armed = rv_timer_start(self, 250, 0, build_later, (void *)1) != NULL;
        return;
    }
    build_various_artists();
}

/* The row names live outside the string banks. Include them in Apple's
 * pass. Various Artists builds after each finished pass. */
static uint32_t build_texts(uint32_t preloader, uint32_t kind, uint32_t incremental,
                            const void *next)
{
    if (languages_count())
        preload_glyphs((void *)preloader, incremental, NULL, add_names);
    uint32_t done = rv_hook_next(next, preloader, kind, incremental, 0, 0, 0);
    if (done)
        build_various_artists();
    return done;
}

static void save(const char *locale)
{
    uint32_t n = 0;
    while (locale[n])
        n++;
    rv_setting_write(self, KEY_LOCALE, RV_SETTING_TYPE_STRING, locale, n);
}

/* Apple's lookup of every resource: (service, type, id, out). */
static int get_resource(void *svc, uint32_t type, uint32_t id, void **out, const void *next)
{
    if (bank && type == Resource_String) {
        uint32_t bytes;
        void *text = ResourceBank_GetResource(bank, type, id, &bytes);
        if (text) {
            *out = text;
            return 1;
        }
    }
    return (int)rv_hook_next(next, (uint32_t)svc, type, id, (uint32_t)out, 0, 0);
}

/* A row's name: (model, row). Apple's rows show their region while a
 * variant ships. The added rows show their endonyms. */
static const char *row_name(void *model, uint32_t row, const void *next)
{
    if (row >= APPLE_ROWS)
        return languages_name(first + row - APPLE_ROWS);
    char locale[6] = "en_US";
    uint32_t code = RV_FIELD(apple_row(row), SettingsLanguage_code, uint32_t);
    if (code) {
        locale[0] = (char)(code >> 24);
        locale[1] = (char)(code >> 16);
        locale[3] = (char)(code >> 8);
        locale[4] = (char)code;
    }
    int index = languages_find(locale);
    if (index >= 0 && (uint32_t)index < first)
        return languages_name((uint32_t)index);
    return (const char *)rv_hook_next(next, (uint32_t)model, row, 0, 0, 0, 0);
}

/* Whether the Scripts extension draws `script`. UI task. */
static int draws(const char *script)
{
    const struct scripts_service *scripts = rv_extension_service(SCRIPTS_ID);
    return scripts && scripts->supports(script);
}

/* A row is chosen: (model, row). An added row stores its base. Apple then
 * selects the base's bank and rebuilds its views. */
static uint32_t set_language(void *model, uint32_t row, const void *next)
{
    if (row >= APPLE_ROWS) {
        uint32_t index = first + row - APPLE_ROWS;
        char script[5] = "";
        if (index < languages_count())
            languages_script(languages_get(index), script);
        if (index >= languages_count() || (script[0] && !draws(script)) || !take(index))
            return 0;
        /* Before Apple's views read again. */
        preload_bank();
        save(languages_get(index)->locale);
        row = row_of(code_of(languages_get(index)->base));
    } else if (chosen >= 0) {
        save("");
        drop();
    }
    uint32_t result = rv_hook_next(next, (uint32_t)model, row, 0, 0, 0, 0);
    build_later(NULL);
    return result;
}

static struct rv_hook rows = RV_HOOK_WORD(RV_SITE_SettingsModel_LanguageCount_word, 0);
static const struct rv_hook hooks[] = {
    RV_HOOK_REPLACE(RV_SITE_SettingsModel_GetLanguageName_call, row_name),
    RV_HOOK_FILTER(RV_SITE_LanguageResourceService_GetResource_slot, get_resource),
    RV_HOOK_REPLACE(RV_SITE_SettingsModel_SetLanguage_entry, set_language),
    RV_HOOK_FILTER(RV_SITE_UI_PreloadScreenGlyphs_BuildNormal_call, build_texts),
};

/* The saved language, while Apple's preference is its base. */
static void restore(void)
{
    char locale[8] = {0};
    rv_setting_read(self, KEY_LOCALE, locale, sizeof locale - 1);
    int index = locale[0] ? languages_find(locale) : -1;
    uint32_t base = index >= (int)first ? row_of(code_of(languages_get((uint32_t)index)->base)) : 0;
    if (index < (int)first ||
        Preferences_GetLanguage() != RV_FIELD(apple_row(base), SettingsLanguage_preference, uint32_t)) {
        int was = chosen >= 0;
        drop();
        if (was) {
            reload();
            build_later(NULL);
        }
        return;
    }
    if ((index >= 0 && languages_record((uint32_t)index) == (uint32_t)chosen) ||
        !take((uint32_t)index))
        return;
    /* Before the views read again: the date strings resolve their names
     * through the lookup. */
    preload_bank();
    reload();
}

static void bind_rows(void)
{
    rows.word =
        0xe3a00000u | (APPLE_ROWS + languages_count() - first); /* mov r0, #rows */
    rv_hook_bind(self, &rows);
}

/* After boot every extension runs: the rows of the scripts Scripts draws
 * join the list before the saved language is looked up. */
static void restore_later(void *arg)
{
    (void)arg;
    uint32_t before = languages_count();
    if (languages_show(draws) != before) {
        rv_hook_unbind(self, &rows);
        bind_rows();
    }
    restore();
    /* Apple's boot pass ends before Apple selects the language bank. */
    build_later(NULL);
}

static void setting_changed(uint16_t key)
{
    if (key != RV_SETTING_KEY_ALL)
        return;
    if (!rows.word) {
        languages_read();
        while (first < languages_count() && !languages_get(first)->bytes)
            first++;
        bind_rows();
        /* At boot the extension loads inside Apple's preferences load, before
         * the string service and the views exist: the event loop restores. */
        rv_timer_start(self, 1, 0, restore_later, NULL);
        return;
    }
    restore();
}

/* The core unbinds the hooks after this. The kept banks stay in Apple's
 * heap: Apple's views may point into them. */
static void unload(void)
{
    if (chosen >= 0) {
        KeyedArray_Remove(banks(), chosen_code);
        chosen = -1;
        bank = NULL;
        reload();
    }
    kept = NULL;
}

/* The chosen language's script, for Scripts. Any task. */
static const char *chosen_script(void)
{
    static char script[5];
    if (chosen < 0)
        return "";
    languages_script(languages_record_get((uint32_t)chosen), script);
    return script;
}

static const struct languages_service languages_service = {chosen_script};

static const struct rv_descriptor extension = {
    .size = sizeof extension,
    RV_HOOKS(hooks),
    .unload = unload,
    .setting_changed = setting_changed,
    .service = &languages_service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &extension;
}
