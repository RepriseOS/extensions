/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_api.h"

int sync_mount(void);
const char *sync_filesystem(void);
const char *sync_dir_error(int *code);
int sync_playlist_alias(char *path, uint32_t capacity, uint32_t size);
int sync_flush(void);
uint32_t sync_time(void);
extern rv_extension_handle sync_self;
