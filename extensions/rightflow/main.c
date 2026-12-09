/* SPDX-License-Identifier: GPL-3.0-only */

#include "language_menu.h"
#include "rtl.h"
#include "rv_api.h"

static rv_extension_handle extension;
static int applied;

static void settings_loaded(uint16_t key)
{
    if (key != RV_SETTING_KEY_ALL) {
        rv_setting_flush();
        return;
    }

    if (!applied) {
        uint32_t policy = rightflow_hebrew_enabled(extension)
            ? RTL_METADATA_HEBREW | RTL_METADATA_LEFT_ELLIPSIS | RTL_METADATA_SCROLL_FROM_RIGHT
            : 0;
        rtl_set_metadata_policy(policy);
        applied = 1;
    }
}

static void unload(void)
{
    rtl_set_metadata_policy(0);
    applied = 0;
}

static struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
    .setting_changed = settings_loaded,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle self)
{
    extension = self;
    rightflow_language_menu_init(&descriptor);
    return &descriptor;
}
