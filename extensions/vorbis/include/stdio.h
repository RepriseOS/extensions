/* SPDX-License-Identifier: GPL-3.0-only */

/* The freestanding toolchain has no stdio.h; Tremor's decoder files include
 * it and use the seek origins at most. */
#ifndef VORBIS_STDIO_H
#define VORBIS_STDIO_H
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
