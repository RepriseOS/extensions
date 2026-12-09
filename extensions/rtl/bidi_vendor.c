/* SPDX-License-Identifier: GPL-3.0-only */

#define SB_CONFIG_UNITY
#define malloc metadata_allocate
#define free metadata_free
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include "vendor/SheenBidi/Source/SheenBidi.c"
#pragma GCC diagnostic pop
