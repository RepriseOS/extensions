/* SPDX-License-Identifier: GPL-3.0-only */

/* The glass module: the panes of glass and what lies on them. */

#include "ext.h"
#include "glass_views.h"
#include "services.h"

rv_extension_handle self;
const struct main_service *main_module;
struct style_state *style_state;

static const struct glass_service service = {glass_views_follow, glass_views_hold};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    style_state = main_module->style;
    return &module;
}
