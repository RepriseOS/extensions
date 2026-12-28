/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* A PodBox Arcade cart (.pbg) read without its engine: what a list shows of
 * it. No firmware calls, so test.c runs this on a computer. */

#include <stdint.h>

/* Copies exactly `bytes` bytes from `at`; 0 when it cannot. */
struct cart_file {
    int (*read)(void *ctx, uint32_t at, void *out, uint32_t bytes);
    void *ctx;
    uint32_t bytes;
};

struct cart_chunk {
    uint32_t at, bytes; /* of the payload; bytes 0 for a chunk it lacks */
    uint32_t crc;       /* as the file states it */
};

#define CART_ID_BYTES 17
#define CART_LOGO_MOST 4096 /* a packed logo or a palette list */

struct cart_info {
    char id[CART_ID_BYTES]; /* 16 hex digits */
    char name[64];          /* UTF-8, empty when the file gives none */
    char version[24];
    struct cart_chunk logo, palettes;
};

/* 1 when the file starts as a cart. */
int cart_read_info(const struct cart_file *file, struct cart_info *info);

/* Apple's list artwork: a header, then rows of RGB565. */
#define CART_ICON_SIDE 55
#define CART_ICON_ROW (CART_ICON_SIDE + 1) /* pixels a row takes in the file */
#define CART_ICON_BYTES (16 + CART_ICON_SIDE * CART_ICON_ROW * 2)

/* The logo at the size of an icon, as an icon file, or the plain icon for a cart
 * without a readable logo. `work` holds CART_WORK_BYTES. */
#define CART_WORK_BYTES (2 * CART_LOGO_MOST + 44 * 44)
void cart_make_icon(const struct cart_file *file, const struct cart_info *info, uint8_t *work,
                    uint8_t icon[CART_ICON_BYTES]);
