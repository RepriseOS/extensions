/* SPDX-License-Identifier: GPL-3.0-only */

/* The fonts module: text in a font other than Helvetica. */

#include "ext.h"
#include "fonts.h"
#include "services.h"

rv_extension_handle self;
const struct main_service *main_module;

static const struct fonts_service service = {
    fonts_module_use,     fonts_module_drawn, fonts_module_streamed,
    fonts_module_missing, fonts_module_hold,  fonts_module_release};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    return &module;
}
