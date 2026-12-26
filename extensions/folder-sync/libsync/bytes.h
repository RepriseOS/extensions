/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_BYTES_H
#define FOLDER_SYNC_LIBSYNC_BYTES_H

#include "../libsync.h"

#ifdef __cplusplus
extern "C" {
#endif

static inline uint32_t read_le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint32_t read_le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static inline void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static inline void write_le16(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static inline void write_le64(uint8_t *p, uint64_t v)
{
    write_le32(p, (uint32_t)v);
    write_le32(p + 4, (uint32_t)(v >> 32));
}

static inline uint64_t read_le64(const uint8_t *p)
{
    return (uint64_t)read_le32(p) | (uint64_t)read_le32(p + 4) << 32;
}

static inline uint32_t mac_time(uint32_t t)
{
    return t + LS_MAC_EPOCH;
}

static inline int is_zero20(const uint8_t *p)
{
    for (int i = 0; i < 20; ++i) {
        if (p[i]) {
            return 0;
        }
    }

    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_BYTES_H */
