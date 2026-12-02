/* SPDX-License-Identifier: GPL-3.0-only */

/* The selection bar's drawer has two renderers for its cached bitmap: the
 * stock one blends fixed colours, the other draws a top line and a gradient
 * from the RAM colour words, behind a branch the stock firmware never takes.
 * That renderer fills from the first word at the top to the second at the
 * bottom, takes its top line from the second word as well and draws no bottom
 * line. The look's stops go into the two words and its top line into a word of
 * its own the line's literal is pointed at. The branch is made unconditional
 * and the cache's bounds cleared, so the next draw builds the bar from them;
 * restore puts the stock words back and lets the branch fall through again. */

#include "selection_bar.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "style.h"

static uint8_t stock_start[4],
    stock_end[4]; /* the RAM words as the firmware had them */
static uint8_t top_line[4];
static int saved, custom; /* the stock words are kept; the hooks are bound */
static const struct rv_hook ram_colors[] = {
    /* `b` to the RAM-colour renderer, in place of the stock `beq` there. */
    RV_HOOK_WORD(RV_SITE_SelectionBar_StyleBranch_word, 0xea000138),
    RV_HOOK_POINTER(RV_SITE_SelectionBar_TopLine_literal, top_line),
};

static void unbind(void)
{
    for (unsigned i = 0; i < RV_COUNT(ram_colors); i++)
        rv_hook_unbind(self, &ram_colors[i]);
    custom = 0;
}

static void redraw(void)
{
    int32_t *bounds = (int32_t *)(SelectionGradient_Bitmap + Bitmap_bounds);
    for (unsigned i = 0; i < 4; i++)
        bounds[i] = 0;
}

/* The Now Playing status icons are drawn once and kept; the model redraws
 * them when told their resources changed. */
static void redraw_play_state(void)
{
    void *service = UI_FindServiceById(Service_NowPlaying);
    if (!service)
        return;
    void *(*interface)(void *, uint32_t) =
        RV_FIELD(RV_FIELD(service, 0, void **), Service_interface_method, void *);
    void *model = interface(service, Interface_Model);
    if (!model)
        return;
    Model_Notify(model, Resource_Draw, Property_PlayStateWhite);
    Model_Notify(model, Resource_Draw, Property_PlayStateBlack);
}

void selection_bar_apply(void)
{
    uint8_t colors[3][4];
    if (!saved) {
        memcpy(stock_start, SelectionBar_RamGradientStart, 4);
        memcpy(stock_end, SelectionBar_RamGradientEnd, 4);
        saved = 1;
    }
    if (style_selection_bar(colors)) {
        memcpy(SelectionBar_RamGradientStart, colors[0], 4);
        memcpy(SelectionBar_RamGradientEnd, colors[1], 4);
        memcpy(top_line, colors[2], 4);
        if (!custom) {
            custom = 1;
            for (unsigned i = 0; i < RV_COUNT(ram_colors) && custom; i++)
                custom = rv_hook_bind(self, &ram_colors[i]) == RV_OK;
            if (!custom)
                unbind();
        }
        redraw();
    } else {
        selection_bar_restore();
    }
    redraw_play_state();
}

void selection_bar_restore(void)
{
    if (saved) {
        memcpy(SelectionBar_RamGradientStart, stock_start, 4);
        memcpy(SelectionBar_RamGradientEnd, stock_end, 4);
    }
    if (custom)
        unbind();
    redraw();
}
