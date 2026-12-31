/* SPDX-License-Identifier: GPL-3.0-only */

/* The folder module: the families of the font folder, for the Font screen. */

#include "ext.h"
#include "font_folder.h"
#include "services.h"

rv_extension_handle self;
const struct main_service *main_module;

static const struct folder_service service = {font_folder_read,   font_folder_forget,
                                              font_folder_family, font_folder_take,
                                              font_folder_find,   font_theme_name};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    return &module;
}
