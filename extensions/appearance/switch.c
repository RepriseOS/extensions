/* SPDX-License-Identifier: GPL-3.0-only */

/* The switch module: reads a theme file, derives artwork, restores stock
 * bitmaps from the firmware file and reopens the fonts on another file.
 * Loaded for a switch, an accent or font change, or unload. */

#include "switch.h"
#include "accent_art.h"
#include "crc.h"
#include "ext.h"
#include "pack.h"
#include "rv_libc.h"
#include "stock.h"
#include "style.h"

rv_extension_handle self;
const struct main_service *main_module;
const struct themed_service *themed_module;
struct style_state *style_state;

static int empty(const uint32_t *bits)
{
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        if (bits[i])
            return 0;
    return 1;
}

static void tint_accents(struct look_state *s)
{
    memset(s->accented, 0, sizeof s->accented);
    accent_art_tint(s->assets, s->accented);
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        s->assets[i] |= s->accented[i];
}

/* The firmware file is checked against the resident bank once per session. */
static int stock_usable(struct look_state *s)
{
    if (!s->stock_checked)
        s->stock_checked = stock_file_matches();
    return s->stock_checked;
}

/* Artwork is half changed: restore every bitmap either look touched and go
 * back to the stock light look. When that fails every bitmap of the attempt
 * stays marked, restored or not, so the next switch reads them all again,
 * and the firmware file is checked again before it. */
static enum switch_result recover(struct look_state *s, const uint32_t *touched)
{
    uint32_t restore[BITMAP_WORDS];
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        restore[i] = s->assets[i] | touched[i];
    int restored = stock_restore(restore);
    memset(&s->active, 0, sizeof s->active);
    if (restored) {
        memset(s->assets, 0, sizeof s->assets);
        memset(s->accented, 0, sizeof s->accented);
    } else {
        memcpy(s->assets, restore, sizeof s->assets);
        s->stock_checked = 0;
    }
    themed_module->assets_drop();
    style_reset();
    themed_module->tint_note_shades(NULL);
    main_module->glass_set(NULL);
    themed_module->tint_refresh();
    return restored ? SWITCH_RECOVERED : SWITCH_RESTORE_FAILED;
}

/* The look's glass, checked before anything changes; `glass` is all zero without any. */
static int glass_read(struct rv_file *file, const struct section *place,
                      uint8_t glass[RVT_GLASS_BYTES])
{
    memset(glass, 0, RVT_GLASS_BYTES);
    if (!place->bytes)
        return 1;
    if (place->bytes < RVT_GLASS_BYTES ||
        rv_file_seek(self, file, place->offset) != RV_OK ||
        !read_exact(file, glass, RVT_GLASS_BYTES))
        return 0;
    /* A later format may add bytes. */
    uint32_t crc = crc32_update(0xffffffffu, glass, RVT_GLASS_BYTES);
    for (uint32_t left = place->bytes - RVT_GLASS_BYTES; left;) {
        uint8_t rest[32];
        uint32_t n = left < sizeof rest ? left : sizeof rest;
        if (!read_exact(file, rest, n))
            return 0;
        crc = crc32_update(crc, rest, n);
        left -= n;
    }
    if (~crc != place->crc)
        return 0;
    static const uint8_t radius_max[RVT_GLASS_ELEMENTS] = {
        [RVT_GLASS_NOW_PLAYING] = RVT_GLASS_NOW_PLAYING_RADIUS_MAX,
        [RVT_GLASS_COVER_FLOW] = RVT_GLASS_COVER_FLOW_RADIUS_MAX,
        [RVT_GLASS_QUICK_SCROLL] = RVT_GLASS_QUICK_SCROLL_RADIUS_MAX,
        [RVT_GLASS_SEARCH] = RVT_GLASS_SEARCH_RADIUS_MAX,
    };
    for (unsigned i = 0; i < RVT_GLASS_ELEMENTS; i++) {
        const uint8_t *pane = glass + RVT_GLASS_PANES + i * RVT_GLASS_PANE_BYTES;
        const uint8_t *extra = pane + RVT_GLASS_EXTRA;
        if (!(glass[0] & 1u << i))
            continue;
        if (pane[RVT_GLASS_BEND] > RVT_GLASS_BEND_MAX ||
            pane[RVT_GLASS_CLEARNESS] > RVT_GLASS_CLEARNESS_MAX ||
            pane[RVT_GLASS_RADIUS] > radius_max[i])
            return 0;
        if (i == RVT_GLASS_NOW_PLAYING &&
            (extra[0] < RVT_GLASS_BAR_MIN || extra[0] > RVT_GLASS_BAR_MAX ||
             (extra[5] & 15) > RVT_GLASS_BAR_RADIUS_MAX ||
             extra[5] >> RVT_GLASS_CONTROL_RADIUS_SHIFT > RVT_GLASS_CONTROL_RADIUS_MAX))
            return 0;
        if (i == RVT_GLASS_SEARCH && extra[4] > RVT_GLASS_FIELD_RADIUS_MAX)
            return 0;
        if (i == RVT_GLASS_COVER_FLOW &&
            (extra[0] < RVT_GLASS_WIDTH_MIN / 2 || extra[0] > extra[1] ||
             extra[1] > RVT_GLASS_WIDTH_MAX / 2))
            return 0;
    }
    return 1;
}

static enum switch_result switch_apply(struct rv_file *file, const struct look *look,
                                       const struct section *place)
{
    struct look_state *s = main_module->state;
    uint32_t target[BITMAP_WORDS], restore[BITMAP_WORDS];
    struct pack pack;
    uint8_t glass[RVT_GLASS_BYTES];
    enum switch_result result;
    memset(target, 0, sizeof target);
    if (!glass_read(file, &look->glass, glass) || !stock_usable(s) ||
        !pack_open(file, look->header_crc, place, &pack))
        return SWITCH_LOAD_FAILED;
    /* Classic's packs carry colours and art only. */
    if (!look->id[0] && !pack_plain(&pack))
        return SWITCH_LOAD_FAILED;
    if (!stock_open())
        return SWITCH_LOAD_FAILED;
    int applied = pack_apply(&pack, target, s->assets);
    if (!applied && empty(target)) {
        /* Nothing changed: the look on the screen keeps its bitmaps. */
        themed_module->assets_reserve(0);
        stock_close();
        return SWITCH_LOAD_FAILED;
    }
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        restore[i] = s->assets[i] & ~target[i];
    if (!applied || !stock_restore(restore)) {
        result = recover(s, target);
        stock_close();
        return result;
    }
    s->active = *look;
    memcpy(s->assets, target, sizeof s->assets);
    themed_module->assets_commit();
    themed_module->style_set((const uint8_t *)pack.style, look->id[0] != 0);
    themed_module->tint_note_shades((const uint8_t *)pack.style + RVT_STYLE_TINTS);
    style_set_dark(look->dark);
    main_module->glass_set(look->glass.bytes ? glass : NULL);
    style_set_accent(look->accent);
    themed_module->tint_refresh();
    tint_accents(s);
    stock_close();
    return SWITCH_OK;
}

static enum switch_result switch_accent(unsigned accent)
{
    struct look_state *s = main_module->state;
    if (!stock_usable(s))
        return SWITCH_LOAD_FAILED;
    s->active.accent = accent;
    style_set_accent(accent);
    themed_module->tint_refresh();
    if (!stock_restore(s->accented))
        return recover(s, s->assets);
    for (unsigned i = 0; i < BITMAP_WORDS; i++)
        s->assets[i] &= ~s->accented[i];
    tint_accents(s);
    return SWITCH_OK;
}

static void switch_restore_all(void)
{
    struct look_state *s = main_module->state;
    if (!empty(s->assets))
        stock_restore(s->assets);
    memset(s->assets, 0, sizeof s->assets);
    memset(s->accented, 0, sizeof s->accented);
    memset(&s->active, 0, sizeof s->active);
    themed_module->assets_drop();
    style_reset();
    themed_module->tint_note_shades(NULL);
    main_module->glass_set(NULL);
}

static const struct switch_service service = {switch_apply,       switch_accent,
                                              switch_restore_all, fonts_reopen,
                                              fonts_begin,        fonts_step};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    themed_module = rv_module_service(self, THEMED_MODULE);
    style_state = main_module->style;
    return &module;
}
