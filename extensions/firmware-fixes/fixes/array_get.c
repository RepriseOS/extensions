/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's lists of views, layers and fonts are arrays whose reader makes three
 * virtual calls to copy one pointer. A menu scroll reads hundreds of thousands
 * of them. array_get.S reads the pointer directly. */

#include "../fix.h"

void array_get_at(void);

static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_Array_GetAt_entry, array_get_at),
};

const struct fix array_get = FIX(hooks);
