/* SPDX-License-Identifier: GPL-3.0-only */

/* libalac/arm.S includes Rockbox's config.h for USE_IRAM, which stays unset:
 * the routines run from the extension's image. */
#include "codeclib.h"
