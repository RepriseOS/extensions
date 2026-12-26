/* SPDX-License-Identifier: GPL-3.0-only */

/* Opening a file walks its whole cluster chain to list the contiguous runs.
 * Apple looks every cluster up on its own, about 160 instructions each, so
 * opening a large library file costs millions. This asks for a FAT32 sector
 * once and reads its 128 entries in a loop. Nothing is written. */

#include "osos-2.0.5.h"
#include "../fix.h"

enum { FAT32 = 8, SECTOR_ENTRIES = 128, BAD_CLUSTER = 0x0ffffff7 };

/* The number of contiguous clusters from `cluster`, `most` at the most, with
 * the cluster after them in *out_next, or the last one at the end of the chain.
 * 0 when a sector does not read. Like Apple's, it steps over a bad cluster. */
static uint32_t on_run(void *volume, uint32_t cluster, uint32_t *out_next,
                       uint32_t most, const void *next)
{
    if (RV_FIELD(volume, FatDrive_fat_type, uint16_t) != FAT32 || cluster < 2 ||
        cluster > RV_FIELD(volume, FatDrive_cluster_count, uint32_t))
        return rv_hook_next(next, (uint32_t)volume, cluster, (uint32_t)out_next, most,
                            0, 0);
    *out_next = 0;
    for (uint32_t run = 1;;) {
        const uint32_t *entries = Fat_GetFatSector(volume, cluster, 0);
        if (!entries)
            return 0;
        do {
            uint32_t entry = entries[cluster % SECTOR_ENTRIES];
            if (entry > BAD_CLUSTER) {
                *out_next = cluster;
                return run;
            }
            cluster++;
            if (entry == BAD_CLUSTER)
                continue;
            if (entry != cluster || run >= most) {
                *out_next = entry;
                return run;
            }
            run++;
        } while (cluster % SECTOR_ENTRIES);
    }
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Fat_BuildExtentMap_GetClusterRun_call, on_run),
};

const struct fix extent_map = FIX(hooks);
