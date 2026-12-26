/* SPDX-License-Identifier: GPL-3.0-only */

/* The stock screens draw in fixed colours, the light look's. Each draw passes
 * one of the core's colour sites, where the colour says what is being drawn:
 * light greys are surfaces, dark greys text, the stock blues accents, the
 * white palette entry highlighted text. The handlers map each to its role and
 * let the draw go on. The mapping is in functions of the colour and the
 * view's id, which the hooks wrap.
 *
 * Derives from the core's former payload/dark_mode.c (01c89f6) by lgreitis and
 * Alex Ball (alexballvideos-netizen). */

#include "render.h"
#include "catalog.h"
#include "ext.h"
#include "glass_views.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "pixel.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "style.h"
#include "tint.h"
#include <stddef.h>

/* Set while a view that keeps its light artwork fills its background, so
 * the fill underneath stays stock too. */
static int stock_fill;

static unsigned bound; /* how many of themed_hooks are bound, from the first */

enum {
    SURFACE_LIGHT_MIN = 0xb0, /* greys from here up are surfaces */
    TEXT_DARK_MAX = 0x80,     /* greys to here are text */
    TEXT_WHITE_MIN = 0xf0,
    NOW_PLAYING_LABEL_SHADE = 77, /* of 255 toward black */
    NOW_PLAYING_LABEL_MAX = 100,  /* brightness cap of the darkened label */
};

/* Which of a bar view's own label colours a draw passes. */
enum bar_slot { BAR_OTHER, BAR_LABEL, BAR_SELECTED };

/* The stock id of a view: a picture pane copied from an Apple template gives
 * its views new ids. */
static uint32_t view_id(uint32_t view)
{
    return rv_ui_stock_view(RV_FIELD(view, View_id, uint32_t));
}

static int same_rgb(const uint8_t *color, const uint8_t *other)
{
    return color[0] == other[0] && color[1] == other[1] && color[2] == other[2];
}

static int grey(const uint8_t *color)
{
    return color[0] == color[1] && color[1] == color[2];
}

static const uint8_t *recolor(const uint8_t *color, const uint8_t *target, uint8_t *out)
{
    out[0] = target[0];
    out[1] = target[1];
    out[2] = target[2];
    out[3] = color[3];
    return out;
}

/* The role offset by the stock shade, so the stock gradations stay. */
static const uint8_t *shade(const uint8_t *color, const uint8_t *target, int offset,
                            uint8_t *out)
{
    for (unsigned i = 0; i < 3; i++)
        out[i] = (uint8_t)clamp(target[i] + offset, 0, 255);
    out[3] = color[3];
    return out;
}

/* Views whose labels keep their stock colour: they sit on their own art. */
static int native_text(uint32_t view)
{
    switch (view) {
    case RES_Alarms_PickDate_Preivew_NumericDay:
    case RES_Settings_DateTime_NumericDay:
    case RES_Settings_DateTime_Preivew_NumericDay:
        return 1;
    default:
        return 0;
    }
}

/* A label's colour in view `view`. White text on the stock blue-grey pane
 * and on dark art takes the text role under a custom light background. */
static const uint8_t *map_text(const uint8_t *color, uint32_t view, uint8_t *mapped)
{
    if (view == RES_Search_Input_Text && !style_from_theme()) {
        if (style_dark() && grey(color) && color[0] <= TEXT_DARK_MAX)
            return recolor(color, Palette_White, mapped);
        return color;
    }
    if (native_text(view))
        return color;
    const uint8_t *text = style_color(RVT_ROLE_TEXT);
    const uint8_t *field =
        view == RES_Search_Input_Text ? tint_field_text_color() : NULL;
    const uint8_t *art = tint_contrast_text_color(view);
    if (art)
        return recolor(color, art, mapped);
    if (field && grey(color) && color[0] <= TEXT_DARK_MAX)
        return recolor(color, field, mapped);
    if (color == Palette_White)
        return recolor(color, style_color(RVT_ROLE_ON_ACCENT), mapped);
    if (same_rgb(color, style_stock_color(RVT_ROLE_ACCENT_FILL)))
        return recolor(color, style_color(RVT_ROLE_ACCENT_FILL), mapped);
    if (same_rgb(color, style_stock_color(RVT_ROLE_ACCENT_TEXT)))
        return recolor(color, style_color(RVT_ROLE_ACCENT_TEXT), mapped);
    /* Apple's label grey becomes the text role. Under a dark text colour,
     * lighter stock greys keep their distance from it. */
    if (grey(color) && color[0] <= TEXT_DARK_MAX)
        return shade(color, text,
                     color_dark(text) ? color[0] - style_stock_color(RVT_ROLE_TEXT)[0]
                                      : -(color[0] / 2),
                     mapped);
    if (grey(color) && color[0] >= TEXT_WHITE_MIN && style_from_theme() &&
        !color_dark(style_color(RVT_ROLE_BACKGROUND)))
        return recolor(color, text, mapped);
    return color;
}

/* A fill's or clear's colour. */
static const uint8_t *map_fill(const uint8_t *color, uint8_t *mapped)
{
    const uint8_t *background = style_color(RVT_ROLE_BACKGROUND);
    if (stock_fill)
        return color;
    if (grey(color) && color[0] >= SURFACE_LIGHT_MIN)
        /* Lighter stock greys become darker surfaces; a dark role inverts that. */
        return shade(color, background,
                     color_dark(background) ? (255 - color[0]) / 4 : color[0] - 255,
                     mapped);
    if (same_rgb(color, style_stock_color(RVT_ROLE_COVER_BORDER)))
        return recolor(color, style_color(RVT_ROLE_COVER_BORDER), mapped);
    if (same_rgb(color, style_stock_color(RVT_ROLE_ACCENT_FILL)))
        return recolor(color, style_color(RVT_ROLE_ACCENT_FILL), mapped);
    return color;
}

/* Views that keep their light artwork in every look, so their background
 * fill must stay stock too. */
static int stock_background(uint32_t view)
{
    switch (view) {
    case RES_NowPlaying_White_Background_View:
    case RES_NowPlaying_Idle_Template:
    case RES_NowPlaying_ChapterArt_BackgroundImage_View:
    case RES_RentalInfo_White_Background_View:
        return 1;
    default:
        return 0;
    }
}

/* Accents alone keep the stock clears and blends. */
static int background_themed(void)
{
    return style_dark() || style_from_theme();
}

/* White also while a look could not bind its hooks: the text is Apple's then. */
void render_background(uint8_t *rgba)
{
    memset(rgba, 255, 4);
    if (bound && background_themed())
        memcpy(rgba, style_color(RVT_ROLE_BACKGROUND), 4);
}

/* The highlighted label on the Now Playing thumb. Without a theme the thumb
 * stays grey. In light, under accent art, the label takes the accent text
 * colour, as Apple's blue label does. Classic dark's thumb is darker. There
 * the label takes the accent fill mixed toward black, or the background under
 * Mono. */
static const uint8_t *map_now_playing_label(const uint8_t *color, uint8_t *mapped)
{
    static const uint8_t black[4] = {0, 0, 0, 255};
    if (!style_dark())
        return style_accent_art_active()
                   ? recolor(color, style_color(RVT_ROLE_ACCENT_TEXT), mapped)
                   : color;
    if (style_mono())
        return recolor(color, style_color(RVT_ROLE_BACKGROUND), mapped);
    const uint8_t *fill = style_color(RVT_ROLE_ACCENT_FILL);
    unsigned brightness = (unsigned)color_brightness(fill) >> 8,
             shade = NOW_PLAYING_LABEL_SHADE;
    /* A bright fill, such as Yellow's, goes further down to the cap. */
    if (brightness * (255 - shade) > NOW_PLAYING_LABEL_MAX * 255)
        shade = 255 - divide(NOW_PLAYING_LABEL_MAX * 255, reciprocal(brightness));
    color_mix(mapped, fill, black, shade);
    mapped[3] = color[3];
    return mapped;
}

/* A bar's label: the highlighted one sits on the selection-tinted thumb, so
 * it takes the on-accent colour; the others follow whatever contrasts with
 * the well art. */
static const uint8_t *map_bar_label(const uint8_t *color, enum bar_slot slot,
                                    unsigned well, uint8_t *mapped)
{
    const uint8_t *derived;
    if (slot == BAR_SELECTED && well == WELL_NOW_PLAYING && !style_from_theme())
        return map_now_playing_label(color, mapped);
    if (slot == BAR_SELECTED)
        return recolor(color, style_color(RVT_ROLE_ON_ACCENT), mapped);
    if (slot == BAR_LABEL && (derived = tint_well_letter_color(well)))
        return recolor(color, derived, mapped);
    return color;
}

/* A calendar day number: the shown month's in black on the active cell, a
 * neighbouring month's in grey, the selected day's in white. The selected
 * cell takes the selection colour wherever accent art does. */
static const uint8_t *map_calendar_day(const uint8_t *color, uint8_t *mapped)
{
    const uint8_t *themed;
    uint8_t mixed[4];
    if (color[0] == 255 && grey(color))
        themed = style_accent_art_active() ? style_color(RVT_ROLE_ON_ACCENT) : NULL;
    else
        themed = tint_calendar_text_color(
            color[0] ? CALENDAR_INACTIVE : CALENDAR_ACTIVE, mixed);
    return themed ? recolor(color, themed, mapped) : color;
}

/* Whether view `id` is the screen lock digit with focus, the one over the
 * focus box. Classic tints that box with the selection colour; a theme's
 * digits all follow its contrast rule. */
static int focused_lock_digit(uint32_t id)
{
    uint32_t digit = id - RES_LockScreen_TumblerDigit0_View;
    if (digit >= 4)
        digit = id - RES_VolumeLimitLockScreen_TumblerDigit0_View;
    return digit < 4 &&
           (int)digit == ScreenLockService_GetFocusedDigit(ScreenLockService_Get());
}

/* Alarm and Date & Time move one highlight behind three labels. Its left
 * edge follows the selected label, whose own flags never change. */
static int focused_picker_value(uint32_t id, const void *view)
{
    if (id < RES_DateTimePicker_Value1 || id > RES_DateTimePicker_Value3)
        return 0;

    void *picker = RV_FIELD(view, View_parent, void *);
    void *selection =
        picker ? View_FindViewById(picker, RES_DateTimePicker_Focus) : NULL;
    return selection && RV_FIELD(selection, View_bounds + Rect_left, int32_t) ==
                            RV_FIELD(view, View_bounds + Rect_left, int32_t);
}

/* (context, rgba, view): every label. */
static uint32_t text_color(uint32_t context, uint32_t rgba, uint32_t view,
                           const void *next)
{
    uint8_t mapped[4];
    uint32_t id = view_id(view);
    if (glass_holds((const void *)view))
        return rv_hook_next(next, context, rgba, view, 0, 0, 0);
    const uint8_t *color = map_text((const uint8_t *)rgba, id, mapped);
    if (!style_from_theme() && style_accent_art_active() &&
        (focused_lock_digit(id) || focused_picker_value(id, (const void *)view)))
        color = recolor(color, style_color(RVT_ROLE_ON_ACCENT), mapped);
    return rv_hook_next(next, context, (uint32_t)color, view, 0, 0, 0);
}

/* (view, text, argument): a label's draw, bound over a dark background. An
 * engraved label is drawn twice, first in light grey one pixel lower. Over a
 * dark background that copy fills the gaps in the letters. The hook draws the
 * label once. */
static uint32_t label_draw(uint32_t view, uint32_t text, uint32_t argument,
                           const void *next)
{
    uint32_t flags = RV_FIELD(view, TextView_text_flags, uint32_t);
    if (!(flags & TextFlags_Engraved))
        return rv_hook_next(next, view, text, argument, 0, 0, 0);
    RV_FIELD(view, TextView_text_flags, uint32_t) = flags & ~TextFlags_Engraved;
    uint32_t result = rv_hook_next(next, view, text, argument, 0, 0, 0);
    RV_FIELD(view, TextView_text_flags, uint32_t) |= TextFlags_Engraved;
    return result;
}

/* The colour a fill or clear onto `surface` uses. On a coverage mask the
 * colour becomes coverage (255 minus its luminance): the white that clears a
 * text bitmap must stay white, or the whole rectangle reads as covered. */
static const uint8_t *fill_color(const void *surface, const uint8_t *color,
                                 uint8_t *mapped)
{
    if ((RV_FIELD(surface, Surface_format, uint16_t) & ~BMapFormat_ByteSwapped) <=
        BMapFormat_Mask8)
        return color;
    return map_fill(color, mapped);
}

/* (surface, rect, rgba, mode, clip): every fill and clear. */
static uint32_t fill_rect(uint32_t surface, uint32_t rect, uint32_t rgba, uint32_t mode,
                          const void *next, uint32_t clip)
{
    uint8_t mapped[4];
    const uint8_t *color =
        fill_color((const void *)surface, (const uint8_t *)rgba, mapped);
    return rv_hook_next(next, surface, rect, (uint32_t)color, mode, clip, 0);
}

/* The fill rule for the background of view `id`, returning the rule it
 * replaces: a view drawn inside another's background gives it back. */
static int enter_background(uint32_t id)
{
    int outer = stock_fill;
    stock_fill = stock_background(id);
    return outer;
}

/* (context, rect, view): a view's background. */
static uint32_t background_fill(uint32_t context, uint32_t rect, uint32_t view,
                                const void *next)
{
    int outer = enter_background(view_id(view));
    uint32_t result = rv_hook_next(next, context, rect, view, 0, 0, 0);
    stock_fill = outer;
    return result;
}

/* A channel as a 16.16 fraction of 255: c * 65536 / 255 is c * 257 plus one
 * for c = 255. */
int32_t render_fraction(uint8_t channel)
{
    return channel * 257 + ((channel + 1) >> 8);
}

/* (red, green, blue, alpha) in 16.16: the GLES clear behind Cover Flow and album art. */
static uint32_t clear_color(uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha,
                            const void *next)
{
    if (background_themed()) {
        const uint8_t *background = style_color(RVT_ROLE_BACKGROUND);
        red = (uint32_t)render_fraction(background[0]);
        green = (uint32_t)render_fraction(background[1]);
        blue = (uint32_t)render_fraction(background[2]);
    }
    return rv_hook_next(next, red, green, blue, alpha, 0, 0);
}

/* The S5L8702 display compositor fills pixels uncovered by every active layer
 * with its background register (DISP +0x24), which stock UI leaves white. Map
 * light greys there to the active theme's background so rapid transitions never
 * flash white, while keeping explicit black for video, photos and games. */
static void apply_display_background(uint32_t color)
{
    DisplayPipe_SetBackgroundColor(NULL, color);
}

static uint32_t stock_display_bg = 0xffffffffu;

static uint32_t map_display_background(uint32_t color)
{
    uint8_t rgba[4] = {(uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color,
                       255};
    uint8_t mapped[4];
    if (!background_themed() || !grey(rgba) || rgba[0] < SURFACE_LIGHT_MIN)
        return color;
    const uint8_t *background = style_color(RVT_ROLE_BACKGROUND);
    const uint8_t *out =
        shade(rgba, background,
              color_dark(background) ? (255 - rgba[0]) / 4 : rgba[0] - 255, mapped);
    return (color & 0xff000000u) | ((uint32_t)out[0] << 16) | ((uint32_t)out[1] << 8) |
           out[2];
}

/* (display, color): the display pipe's compositor background colour. */
static uint32_t display_background(uint32_t display, uint32_t color, const void *next)
{
    stock_display_bg = color;
    return rv_hook_next(next, display, map_display_background(color), 0, 0, 0, 0);
}

static const struct rv_hook display_bg_hook =
    RV_HOOK_FILTER(RV_SITE_DisplayPipe_SetBackgroundColor_slot, display_background);
static int display_bg_bound;

static int bind_display_background(int themed)
{
    if (!themed) {
        if (display_bg_bound) {
            rv_hook_unbind(self, &display_bg_hook);
            display_bg_bound = 0;
            apply_display_background(stock_display_bg);
        }
        return 1;
    }
    if (!display_bg_bound) {
        int result = rv_hook_bind(self, &display_bg_hook);
        if (result == RV_BAD_SITE)
            return 1;
        if (result != RV_OK)
            return 0;
        display_bg_bound = 1;
    }
    apply_display_background(map_display_background(stock_display_bg));
    return 1;
}

/* Older cores expose only the per-pixel blend call. Keep its input colour
 * cached so a reflection never needs to look up the palette per pixel. */
static struct rv_hook reflection_word =
    RV_HOOK_WORD(RV_SITE_ArtworkReflection_Background_word, 0xffff);

static uint32_t reflection_blend(uint32_t pixel, uint32_t background, uint32_t weight,
                                 const void *next)
{
    (void)background;
    return rv_hook_next(next, pixel, reflection_word.word, weight, 0, 0, 0);
}

static const struct rv_hook legacy_blend =
    RV_HOOK_FILTER(RV_SITE_ArtworkReflection_Blend_call, reflection_blend);
static const struct rv_hook *reflection_bound;

static int bind_reflection(int themed)
{
    uint32_t color = themed ? rgb565_pack(style_color(RVT_ROLE_BACKGROUND)) : 0xffff;
    if (reflection_bound && themed && reflection_word.word == color)
        return 1;
    if (reflection_bound) {
        rv_hook_unbind(self, reflection_bound);
        reflection_bound = NULL;
    }
    if (!themed)
        return 1;
    reflection_word.word = color;
    int result = rv_hook_bind(self, &reflection_word);
    if (result == RV_OK)
        reflection_bound = &reflection_word;
    else if (result == RV_BAD_SITE && rv_hook_bind(self, &legacy_blend) == RV_OK)
        reflection_bound = &legacy_blend;
    return reflection_bound != NULL;
}

/* (context, rgba, view): a bitmap view's mask colour. Tinted masks take their
 * tint, or the on-accent colour while highlighted. */
static uint32_t bitmap_color(uint32_t context, uint32_t rgba, uint32_t view,
                             const void *next)
{
    const uint8_t *tinted =
        glass_holds((const void *)view) ? NULL : tint_mask_color((const void *)view);
    return rv_hook_next(next, context, tinted ? (uint32_t)tinted : rgba, view, 0, 0, 0);
}

/* Which of the view's two label colour fields `color` is, by address. */
static enum bar_slot bar_slot(uint32_t rgba, uint32_t view, uint32_t label,
                              uint32_t selected)
{
    return rgba == view + selected ? BAR_SELECTED
           : rgba == view + label  ? BAR_LABEL
                                   : BAR_OTHER;
}

/* (context, rgba, view): the keyboard's key letters, on black well slices. */
static uint32_t keyboard_color(uint32_t context, uint32_t rgba, uint32_t view,
                               const void *next)
{
    uint8_t mapped[4];
    enum bar_slot slot = bar_slot(rgba, view, KeyboardView_letter_color,
                                  KeyboardView_selected_letter_color);
    const uint8_t *color =
        glass_holds((const void *)view)
            ? (const uint8_t *)rgba
            : map_bar_label((const uint8_t *)rgba, slot, WELL_BLACK, mapped);
    return rv_hook_next(next, context, (uint32_t)color, view, 0, 0, 0);
}

/* (context, rgba, view): an option bar's segment labels. */
static uint32_t option_bar_color(uint32_t context, uint32_t rgba, uint32_t view,
                                 const void *next)
{
    uint8_t mapped[4];
    const uint8_t *color = (const uint8_t *)rgba;
    unsigned well = RV_FIELD(view, OptionBarView_style, uint8_t);
    enum bar_slot slot = bar_slot(rgba, view, OptionBarView_label_color,
                                  OptionBarView_selected_label_color);
    if (well < WELLS && !glass_holds((const void *)view))
        color = map_bar_label(color, slot, well, mapped);
    return rv_hook_next(next, context, (uint32_t)color, view, 0, 0, 0);
}

/* (context, rgba, view): the Now Playing Genius slider's label, which Apple
 * draws in black over the slider's well. */
static uint32_t genius_label_color(uint32_t context, uint32_t rgba, uint32_t view,
                                   const void *next)
{
    uint8_t mapped[4];
    const uint8_t *color = glass_holds((const void *)view)
                               ? (const uint8_t *)rgba
                               : map_text((const uint8_t *)rgba, view_id(view), mapped);
    return rv_hook_next(next, context, (uint32_t)color, view, 0, 0, 0);
}

/* (context, rgba): a calendar day number. */
static uint32_t calendar_day_color(uint32_t context, uint32_t rgba, const void *next)
{
    uint8_t mapped[4];
    const uint8_t *color = map_calendar_day((const uint8_t *)rgba, mapped);
    return rv_hook_next(next, context, (uint32_t)color, 0, 0, 0, 0);
}

/* (context, rgba): the calendar's weekday names. */
static uint32_t calendar_header_color(uint32_t context, uint32_t rgba, const void *next)
{
    uint8_t mapped[4], mixed[4];
    const uint8_t *color = (const uint8_t *)rgba;
    const uint8_t *themed = tint_calendar_text_color(CALENDAR_HEADER, mixed);
    if (themed)
        color = recolor(color, themed, mapped);
    return rv_hook_next(next, context, (uint32_t)color, 0, 0, 0, 0);
}

/* (context, source, source_rect, rect, alpha, flags): a bitmap view's or a
 * menu row icon's blit; the site adds the view. */
static uint32_t view_blit(uint32_t context, uint32_t source, uint32_t source_rect,
                          uint32_t rect, const void *next, uint32_t alpha,
                          uint32_t flags)
{
    tint_highlight_begin((const void *)rv_hook_added(next), (const void *)source);
    uint32_t result =
        rv_hook_next(next, context, source, source_rect, rect, alpha, flags);
    tint_highlight_end();
    return result;
}

/* The same for a calendar day cell's marker; the site adds the cell. */
static uint32_t marker_blit(uint32_t context, uint32_t source, uint32_t source_rect,
                            uint32_t rect, const void *next, uint32_t alpha,
                            uint32_t flags)
{
    tint_marker_highlight_begin((const void *)rv_hook_added(next),
                                (const void *)source);
    uint32_t result =
        rv_hook_next(next, context, source, source_rect, rect, alpha, flags);
    tint_highlight_end();
    return result;
}

static const struct rv_hook themed_hooks[] = {
    RV_HOOK_FILTER(RV_SITE_TextView_DrawColor_call, text_color),
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_DrawColor_call, text_color),
    RV_HOOK_FILTER(RV_SITE_GraphicsContext_FillRect_call, fill_rect),
    RV_HOOK_FILTER(RV_SITE_GraphicsContext_ClearRect_call, fill_rect),
    RV_HOOK_FILTER(RV_SITE_View_BackgroundFill_call, background_fill),
    RV_HOOK_FILTER(RV_SITE_CoverFlow_ClearColor_call, clear_color),
    RV_HOOK_FILTER(RV_SITE_AlbumArt_ClearColor_call, clear_color),
    RV_HOOK_FILTER(RV_SITE_BitmapView_DrawColor_call, bitmap_color),
    RV_HOOK_FILTER(RV_SITE_KeyboardView_DrawColor_call, keyboard_color),
    RV_HOOK_FILTER(RV_SITE_OptionBarView_DrawColor_call, option_bar_color),
    RV_HOOK_FILTER(RV_SITE_GeniusSliderView_DrawColor_call, genius_label_color),
    RV_HOOK_FILTER(RV_SITE_CalendarDayCell_DrawColor_call, calendar_day_color),
    RV_HOOK_FILTER(RV_SITE_CalendarView_DrawColor_call, calendar_header_color),
    RV_HOOK_FILTER(RV_SITE_BitmapView_Blit_call, view_blit),
    RV_HOOK_FILTER(RV_SITE_BitmapView_TileBlit_call, view_blit),
    RV_HOOK_FILTER(RV_SITE_MenuRowBitmapView_Blit_call, view_blit),
    RV_HOOK_FILTER(RV_SITE_MenuRowBitmapView_TileBlit_call, view_blit),
    RV_HOOK_FILTER(RV_SITE_CalendarDayCell_TopMarkerBlit_call, marker_blit),
    RV_HOOK_FILTER(RV_SITE_CalendarDayCell_BottomMarkerBlit_call, marker_blit),
};
#define THEMED_HOOKS RV_COUNT(themed_hooks)

static const struct rv_hook engraved_hook =
    RV_HOOK_FILTER(RV_SITE_TextView_DrawString_entry, label_draw);
static int engraved_bound; /* engraved_hook is bound */

static int bind_engraved(int dark)
{
    if (engraved_bound && !dark) {
        rv_hook_unbind(self, &engraved_hook);
        engraved_bound = 0;
    }
    if (dark && !engraved_bound)
        engraved_bound = rv_hook_bind(self, &engraved_hook) == RV_OK;
    return engraved_bound == dark;
}

int render_bind(int on)
{
    if (on) {
        while (bound < THEMED_HOOKS &&
               rv_hook_bind(self, &themed_hooks[bound]) == RV_OK)
            bound++;
        if (bound == THEMED_HOOKS && bind_reflection(background_themed()) &&
            bind_display_background(background_themed()) &&
            bind_engraved(color_dark(style_color(RVT_ROLE_BACKGROUND))))
            return 1;
    }
    bind_engraved(0);
    bind_display_background(0);
    bind_reflection(0);
    while (bound)
        rv_hook_unbind(self, &themed_hooks[--bound]);
    return !on;
}
