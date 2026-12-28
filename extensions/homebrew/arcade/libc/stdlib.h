/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* For engine/fixedpoint/fixedpoint.c. */
static inline int abs(int value)
{
    return value < 0 ? -value : value;
}
