// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_WRITES_H
#define FOLDER_WRITES_H
#include <stdint.h>

/* The disk blocks a computer wrote, as at most WRITE_RANGES ranges. A full
 * set joins its two closest ranges, so it covers every written block and may
 * cover others. */
enum { WRITE_RANGES = 128 };

struct writes {
    uint32_t count;

    struct {
        uint32_t first, last;
    } range[WRITE_RANGES]; /* ascending, with a gap between neighbours */
};

void writes_add(struct writes *, uint32_t first, uint32_t count);
int writes_touch(const struct writes *, uint32_t first, uint32_t count);

/* The writes on one partition: its first unit is `start`, and a unit of `from`
 * becomes `scale` of `to`. */
void writes_within(struct writes *to, const struct writes *from, uint32_t start, uint32_t scale);

enum disk_command { DISK_READS, DISK_WRITES, DISK_UNKNOWN };
/* Decodes a USB mass storage command block wrapper. DISK_UNKNOWN stands for a
 * command that may change the disk in a way first and count do not describe. */
enum disk_command disk_command(const uint8_t *cbw, uint32_t *first, uint32_t *count);
#endif
