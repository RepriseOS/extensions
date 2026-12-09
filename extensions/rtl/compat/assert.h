/* SPDX-License-Identifier: GPL-3.0-only */

/* The lookup library is compiled in release mode on the firmware target. */
#define assert(condition) ((void)sizeof(!!(condition)))
