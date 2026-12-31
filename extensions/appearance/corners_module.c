/* SPDX-License-Identifier: GPL-3.0-only */

/* The corners module: covers in space with round corners. */

#include "cover_corners.h"
#include "cover_lines.h"
#include "ext.h"
#include "services.h"

rv_extension_handle self;
const struct main_service *main_module;

static const struct corners_service service = {
    {COVER_CURVE_ID, corners_drops, corners_blend, corners_quad},
    corners_follow,
    cover_lines_smooth,
};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    main_module = rv_module_service(self, 0);
    return &module;
}
