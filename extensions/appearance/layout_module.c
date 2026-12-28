/* SPDX-License-Identifier: GPL-3.0-only */

/* The layout module: full-width menus. */

#include "ext.h"
#include "menu_layout.h"
#include "services.h"

rv_extension_handle self;

static const struct layout_service service = {full_menus_follow};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
