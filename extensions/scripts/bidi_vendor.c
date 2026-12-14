/* SPDX-License-Identifier: GPL-3.0-only */

#define SB_CONFIG_UNITY
#define malloc bidi_allocate
#define free bidi_free
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include "vendor/SheenBidi/Source/SheenBidi.c"
#pragma GCC diagnostic pop
