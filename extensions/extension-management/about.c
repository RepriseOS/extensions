/* SPDX-License-Identifier: GPL-3.0-only */

/* Settings > About counts songs, videos and more on its second page. The right
 * column has three rows and the left one four. The free fourth row takes
 * "Extensions" and the number the Extensions row in Settings shows.
 *
 * The firmware builds the page once at UI start, before extensions start. The
 * first time the page opens, the two texts join it as copies of the Contacts
 * row, at the height of the iTunes U row. A text view with TextView_no_property
 * set keeps TextView_text and reads no source. */

#include "about.h"
#include "osos-2.0.5.h"
#include "reprise.h"
#include "rv_ui.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_text.h"

/* The text descriptors of RES_About_Count_Template: four labels and their
 * values on the left, three labels and their values on the right. */
enum { ITUNES_U_LABEL = 3, CONTACTS_LABEL = 10, CONTACTS_VALUE = 13, TEXTS = 14 };

enum { DESCRIPTOR_BYTES = 140, BLOCK_BYTES = 8 + DESCRIPTOR_BYTES };

/* The widths of the two texts. "Erweiterungen" needs more than the 89 px of
 * Apple's labels. The value keeps room for three digits. */
enum { LABEL_WIDTH = 108, VALUE_WIDTH = 24 };

static rv_extension_handle self;
static void *label, *value;
static char number[16];

/* Descriptor `index` of the page, NULL when the resource looks different. */
static const uint32_t *descriptor(const uint8_t *views, uint32_t index)
{
    const uint32_t *block = (const uint32_t *)(views + 4 + index * BLOCK_BYTES);
    return block[0] == DESCRIPTOR_BYTES && block[1] == ViewType_Text ? block + 2 : NULL;
}

/* A copy of text `from` in the row of text `row`, in the same parent. The word
 * at `width_at` holds its width, counted from the edge it aligns to. */
static void *add_text(void *page, const uint32_t *from, const uint32_t *row,
                      uint32_t width_at, uint32_t width)
{
    void *(*find)(void *, uint32_t) =
        RV_FIELD(RV_FIELD(page, 0, const void *), View_find_view_method, void *);
    void *original = find(page, from[ViewDescriptor_id / 4]);
    if (!original)
        return NULL;
    uint32_t copy[DESCRIPTOR_BYTES / 4];
    memcpy(copy, from, sizeof copy);
    copy[ViewDescriptor_id / 4] = 0;
    copy[ViewDescriptor_top_offset / 4] = row[ViewDescriptor_top_offset / 4];
    copy[width_at / 4] = width;
    void *text = TextView_CreateFromDescriptor(
        NULL, RV_FIELD(original, View_parent, void *), NULL, copy);
    /* The page was enabled before this text joined it. */
    void (*parent_enabled)(void *, int) =
        RV_FIELD(RV_FIELD(text, 0, const void *), View_parent_enabled_method, void *);
    parent_enabled(text, 1);
    return text;
}

static void add_row(void *page)
{
    const uint8_t *views = ResourceService_GetResource(
        UI_GetResourceService(), Resource_View, RES_About_Count_Template);
    if (!views || *(const uint32_t *)views != TEXTS)
        return;
    const uint32_t *row = descriptor(views, ITUNES_U_LABEL);
    const uint32_t *left = descriptor(views, CONTACTS_LABEL);
    const uint32_t *right = descriptor(views, CONTACTS_VALUE);
    if (!row || !left || !right)
        return;
    label = add_text(page, left, row, ViewDescriptor_right_offset, LABEL_WIDTH);
    value = add_text(page, right, row, ViewDescriptor_left_offset, VALUE_WIDTH);
}

static void set_text(void *view, const char *text)
{
    if (!view)
        return;
    RV_FIELD(view, TextView_no_property, uint8_t) = 1;
    RV_FIELD(view, TextView_text, const char *) = text;
    RV_FIELD(view, TextView_text_changed, uint8_t) = 1;
    TextView_SizeToText(view);
}

/* Runs for each kind of resource of each part of a screen that opens. */
static uint32_t apply_resources(void *manager, uint32_t screen, void *view,
                                const uint32_t *instance, const void *next,
                                uint32_t type, uint32_t own_views)
{
    if (instance && type == Resource_VLyt && view &&
        instance[SsinInstance_template / 4] == RES_About_Count_Template) {
        static int added;
        if (!added)
            add_row(view);
        added = 1;
        rv_format_number(number, sizeof number, (reprise_extension_count)());
        set_text(label, rv_text(self, RV_TEXT(extensions)));
        set_text(value, number);
    }
    return rv_hook_next(next, (uint32_t)manager, screen, (uint32_t)view,
                        (uint32_t)instance, type, own_views);
}

static const struct rv_hook hook =
    RV_HOOK_FILTER(RV_SITE_UI_ApplyInstanceResources_entry, apply_resources);

void about_start(rv_extension_handle handle)
{
    self = handle;
    if (reprise_extension_count)
        rv_hook_bind(self, &hook); /* the site needs API 2.45 */
}
