/* SPDX-License-Identifier: GPL-3.0-only */

/* What the box does to the views of Apple's lists, and what it leaves behind. */

#undef NDEBUG
#include <assert.h>
#include <string.h>

#include "../box.c"

rv_extension_handle self;

enum { LIST_FLAGS = 0x105, LIST_OFFSET = -3 };

static _Alignas(8) uint8_t manager[0x200];
static _Alignas(8) uint8_t all[0x800], back[0x800], text[0x800], digits[0x800];
static void *methods[0x200];
static int owner, there, has_sorting, has_memory, is_wide;
static uint8_t *const views[] = {all, back, text, digits};
static int visible[4];
static int refreshed[4], laid_out, redrawn;

static int number(const void *view)
{
    for (int i = 0; i < 4; i++)
        if (views[i] == view)
            return i;
    assert(0);
    return 0;
}

static void on_show(void *view, int shown)
{
    visible[number(view)] = shown;
}

static void on_refresh(void *view)
{
    assert(visible[0] && visible[1]); /* a hidden picture has no size */
    refreshed[number(view)]++;
}

void *UI_GetLayoutManager(void)
{
    return manager;
}

void *UI_FindTemplateView(void *of, uint32_t id)
{
    assert(of == &owner && id == RES_QuickScroll_Template);
    return there ? all : NULL;
}

void *View_FindViewById(void *view, uint32_t id)
{
    assert(view == all);
    return id == RES_QuickScroll_Background ? back
           : id == RES_QuickScroll_Text     ? text
           : id == RES_QuickScroll_123      ? digits
                                            : NULL;
}

void View_RequestLayout(void *view)
{
    assert(view == all);
    laid_out++;
}

void View_InvalidateBounds(void *view)
{
    assert(view == all && visible[0]);
    redrawn++;
}

static int widen_box(int wide)
{
    is_wide = wide && has_memory;
    return !wide || has_memory;
}

static const struct library_sorting_service sorting_service = {.widen_box = widen_box};

const void *(rv_extension_service)(const char *id)
{
    assert(!strcmp(id, LIBRARY_SORTING_ID));
    return has_sorting ? &sorting_service : NULL;
}

static uint32_t flags(void)
{
    return RV_FIELD(text, TextView_text_flags, uint32_t);
}

static int32_t offset(void)
{
    return RV_FIELD(all, View_constraints + ViewConstraints_bottom_offset, int32_t);
}

/* The views take up what the last box_show wrote. */
static int is_drawn(void)
{
    int drawn = redrawn == 1 && refreshed[1] == 1 && refreshed[3] == 1 &&
                RV_FIELD(text, TextView_text_changed, uint8_t) == 1;
    redrawn = refreshed[1] = refreshed[3] = 0;
    RV_FIELD(text, TextView_text_changed, uint8_t) = 0;
    return drawn;
}

static int shows(const char *expected)
{
    assert(is_drawn());
    const char *written = RV_FIELD(text, TextView_text, const char *);
    return visible[0] && visible[1] && visible[2] && !visible[3] &&
           !strcmp(written, expected) && flags() == (LIST_FLAGS | TextFlags_KeepText) &&
           offset() == LIST_OFFSET - 2 * RAISED;
}

static int is_back(void)
{
    return !visible[0] && !visible[1] && !visible[2] && !visible[3] && !is_wide &&
           flags() == LIST_FLAGS && offset() == LIST_OFFSET &&
           !RV_FIELD(text, TextView_text, const char *);
}

int main(void)
{
    methods[View_show_method / sizeof(void *)] = (void *)on_show;
    methods[View_refresh_method / sizeof(void *)] = (void *)on_refresh;
    for (int i = 0; i < 4; i++)
        RV_FIELD(views[i], 0, void **) = methods;
    RV_FIELD(manager, LayoutManager_template_owner, void *) = &owner;
    RV_FIELD(text, TextView_text_flags, uint32_t) = LIST_FLAGS;
    RV_FIELD(all, View_constraints + ViewConstraints_bottom_offset, int32_t) =
        LIST_OFFSET;

    box_show('A'); /* the firmware has no such view: nothing happens */
    box_hide();
    assert(is_back());

    there = 1;
    box_show('A');
    assert(shows("A"));
    box_show('B'); /* the box is raised once */
    assert(shows("B"));
    box_show(LABEL_DIGITS);
    assert(is_drawn() && laid_out == 1);
    assert(visible[0] && visible[1] && !visible[2] && visible[3]);
    box_hide();
    assert(is_back() && laid_out == 2);
    box_hide();
    assert(is_back());

    has_sorting = 1;
    box_show(LABEL_YEAR + 1995);
    assert(shows("'95") && !is_wide);
    box_hide();
    assert(is_back());
    has_memory = 1;
    box_show(LABEL_YEAR + 2004);
    assert(shows("2004") && is_wide);
    box_show('C');
    assert(shows("C") && !is_wide);
    box_show(LABEL_YEAR + 805);
    assert(shows("0805") && is_wide);
    box_hide();
    assert(is_back());
    return 0;
}
