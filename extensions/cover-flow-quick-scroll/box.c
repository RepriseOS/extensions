/* SPDX-License-Identifier: GPL-3.0-only */

/* The box is the one of Apple's lists. The firmware makes its views once, when it starts,
 * and every list shows the same ones: the picture of the box, a text and a picture for
 * digits. Cover Flow has them above its covers when they are shown. A list binds them to
 * its own labels when it opens. box_hide() puts back what these bindings do not cover. */

#include "box.h"
#include "../library-sorting/service.h"
#include "ext.h"
#include "labels.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"

enum { RAISED = 17 }; /* from the middle of a list to the middle of the front cover */

static struct {
    void *all, *back, *text, *digits; /* `all` is NULL while the box is hidden */
    uint32_t text_flags;              /* as the lists have them */
} box;

static char letters[5];

static void show(void *view, int shown)
{
    RV_METHOD(view, View_show_method, void (*)(void *, int))(view, shown);
}

static void refresh(void *view)
{
    RV_METHOD(view, View_refresh_method, void (*)(void *))(view);
}

/* The box is in the middle of its parent, so the lower edge moves it by half. */
static void raise_box(int by)
{
    RV_FIELD(box.all, View_constraints + ViewConstraints_bottom_offset, int32_t) -=
        2 * by;
    View_RequestLayout(box.all);
}

static int find_box(void)
{
    void *owner = RV_FIELD(UI_GetLayoutManager(), LayoutManager_template_owner, void *);
    void *all = owner ? UI_FindTemplateView(owner, RES_QuickScroll_Template) : NULL;
    if (!all)
        return 0;
    box.back = View_FindViewById(all, RES_QuickScroll_Background);
    box.text = View_FindViewById(all, RES_QuickScroll_Text);
    box.digits = View_FindViewById(all, RES_QuickScroll_123);
    if (!box.back || !box.text || !box.digits)
        return 0;
    box.all = all;
    box.text_flags = RV_FIELD(box.text, TextView_text_flags, uint32_t);
    RV_FIELD(box.text, TextView_text_flags, uint32_t) |= TextFlags_KeepText;
    raise_box(RAISED);
    return 1;
}

static int widen(int wide)
{
    const struct library_sorting_service *sorting =
        (rv_extension_service)(LIBRARY_SORTING_ID);
    return sorting && sorting->widen_box(wide);
}

static void write_year(uint32_t year, int wide)
{
    for (uint32_t i = 4; i--; year /= 10)
        letters[i] = (char)('0' + year % 10);
    if (!wide) { /* as the lists of Library Sorting do */
        letters[0] = '\'';
        letters[1] = letters[2];
        letters[2] = letters[3];
        letters[3] = 0;
    }
}

void box_show(uint32_t label)
{
    if (!box.all && !find_box())
        return;
    int year = label >= LABEL_YEAR, digits = label == LABEL_DIGITS;
    int wide = widen(year);
    if (year) {
        write_year(label - LABEL_YEAR, wide);
    } else {
        letters[0] = (char)label;
        letters[1] = 0;
    }
    RV_FIELD(box.text, TextView_text, const char *) = letters;
    RV_FIELD(box.text, TextView_text_changed, uint8_t) = 1;
    show(box.all, 1);
    show(box.back, 1);
    show(box.text, !digits);
    show(box.digits, digits);
    refresh(box.back); /* a hidden picture has no size */
    refresh(box.digits);
    View_InvalidateBounds(box.all);
}

void box_hide(void)
{
    if (!box.all)
        return;
    show(box.back, 0);
    show(box.text, 0);
    show(box.digits, 0);
    show(box.all, 0);
    widen(0);
    /* The text view loads its text for each picture again. */
    RV_FIELD(box.text, TextView_text_flags, uint32_t) = box.text_flags;
    RV_FIELD(box.text, TextView_text, const char *) = NULL;
    raise_box(-RAISED);
    box.all = NULL;
}
