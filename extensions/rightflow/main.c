/* SPDX-License-Identifier: GPL-3.0-only */

#include "rtl.h"
#include "rv_api.h"

static void unload(void)
{
    rtl_set_metadata_policy(0);
}

static const struct rv_descriptor descriptor = {
    .size = sizeof descriptor,
    .unload = unload,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle self)
{
    (void)self;
    rtl_set_metadata_policy(RTL_METADATA_ENABLED | RTL_METADATA_LEFT_ELLIPSIS |
                            RTL_METADATA_SCROLL_FROM_RIGHT);
    return &descriptor;
}
