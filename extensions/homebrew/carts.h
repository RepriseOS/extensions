/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* PodBox Arcade carts, .pbg files at the top of a content folder, in Apple's
 * Games list. A cart is one file, so its entry has a virtual id: Apple asks
 * for the paths of a package of that name, and carts_path answers with the
 * files that stand in for it. */

#include <stdint.h>

#include "rv_api.h"

#define CACHE_FOLDER "/Reprise/Cache/Extensions/homebrew/"

struct carts; /* of one scan, made with rv_alloc; NULL without any */

/* 1 for a file name that may be a cart's. */
int is_cart_name(const char *name);

/* Reads the carts of `content`, a content folder, by file name, and adds them
 * to Apple's `list`; NULL only reads them. Of files with one id the first
 * counts. Icons are kept in the folder `icons` of the cache folder. */
struct carts *carts_scan(rv_extension_handle self, void *list, const char *content,
                         const char *icons);
unsigned carts_count(const struct carts *carts);

#define CART_LISTED_ID_BYTES 21 /* pbg-, 16 hex digits and the NUL */

/* The file name of the cart listed as `id`; NULL for another id. */
const char *carts_file(const struct carts *carts, const char *id);
/* The file name of its icon in the icons folder. */
#define CART_ICON_NAME_BYTES 48
void carts_icon(const struct carts *carts, const char *id, char name[CART_ICON_NAME_BYTES]);

/* The leaves a cart's package has. */
#define CART_LEAF "cart.pbg"
#define CART_ICON_LEAF "icon.raw.lcd5"
