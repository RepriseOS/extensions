/* SPDX-License-Identifier: GPL-3.0-only */

/* The rows module: round selection bars and the playback bar with round ends. */

#include "ext.h"
#include "list_rows.h"
#include "services.h"

rv_extension_handle self;
const struct main_service *main_module;

static void follow(int radius, int pictures, int playback, const uint8_t *glass)
{
    rows_shape(radius, pictures, glass);
    playback_bar_shape(playback);
}

static const struct rows_service service = {follow, rows_restore};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    return &module;
}
