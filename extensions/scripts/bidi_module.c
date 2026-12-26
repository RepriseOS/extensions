/* SPDX-License-Identifier: GPL-3.0-only */

/* The bidi module: right-to-left text in visual order, for main. */

#include "bidi.h"
#include "bidi_service.h"
#include "rv_api.h"

static rv_extension_handle self;

void *bidi_allocate(size_t bytes)
{
    return rv_alloc(self, bytes);
}

void bidi_free(void *block)
{
    if (block)
        rv_free(self, block);
}

static const struct bidi_service service = {bidi_visual, bidi_starts_rtl,
                                            bidi_skip_cluster};

static const struct rv_descriptor module = {.size = sizeof module, .service = &service};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
