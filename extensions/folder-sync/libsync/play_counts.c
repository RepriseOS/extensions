/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* Merges the iPod's Play Counts file (one entry per track, in iTunesDB order) into the
 * tracks, as libgpod does. Runs before the track order changes. */
void apply_counts(uint8_t *h, const uint8_t *e)
{
    uint32_t pc = read_le32(e), lp = read_le32(e + 4), bm = read_le32(e + 8);

    if (ls_state.count_stride >= 16) {
        h[0x1f] = (uint8_t)read_le32(e + 12);
    }
    if (lp) {
        write_le32(h + 0x58, lp);
    }
    if (bm) {
        write_le32(h + 0x6c, bm);
    }

    write_le32(h + 0x50, read_le32(h + 0x50) + pc);
    write_le32(h + 0x54, read_le32(h + 0x54) + pc);
    if (pc) {
        h[0xb2] = 1;
    }
    if (ls_state.count_stride >= 0x1c) {
        write_le32(h + 0x9c, read_le32(h + 0x9c) + read_le32(e + 20));
        if (read_le32(e + 24)) {
            write_le32(h + 0xa0, read_le32(e + 24));
        }
    }
}

/* One if merged, zero if absent, negative on error. */
int merge_playcounts(const char *path)
{
    int fd = ls_open_known(path);
    long n;
    uint8_t header[16];
    int ok;
    uint32_t hl, cnt;
    uint32_t keep;

    if (fd == LS_MISSING) {
        return 0;
    }
    if (fd < 0) {
        ls_diagnostic("open %s code=%d", path, fd);
        return -1;
    }

    n = ls_fsize(fd);

    ok = n >= 16 && n <= 8 * 1024 * 1024 && ls_read(fd, header, 16) == 16;
    if (!ok || memcmp(header, "mhdp", 4)) {
        ls_close(fd);
        return -1;
    }

    hl = read_le32(header + 4);
    cnt = read_le32(header + 12);
    ls_state.count_stride = read_le32(header + 8);
    keep = ls_state.count_stride < 28 ? ls_state.count_stride : 28;
    if (hl < 16 || keep < 12 || cnt != (uint32_t)ls_state.old_count ||
        (uint64_t)hl + (uint64_t)cnt * ls_state.count_stride > (uint64_t)n) {
        ls_close(fd);
        return -1;
    }

    ls_state.source.valid = 0;
    struct reader counts = {.fd = fd, .size = n, .data = ls_state.source.data};

    for (uint32_t i = 0; i < cnt; ++i) {
        const uint8_t *e = window_at(&counts, hl + i * ls_state.count_stride, keep);

        if (e == NULL) {
            ls_close(fd);
            return -1;
        }

        {
            uint8_t *copy = alloc_persistent(keep);
            if (copy == NULL) {
                ls_close(fd);
                return no_memory();
            }
            memcpy(copy, e, keep);
            ls_state.old_tracks[i].counts = copy;
        }
    }

    return ls_close(fd) ? -1 : 1;
}
