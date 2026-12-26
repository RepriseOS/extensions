/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* A positive result requests one buffered retry before reporting a mismatch. */
int verify_stream(const char *path, uint32_t expected_len, const uint8_t *fwid, uint8_t *image,
                  uint32_t chunk)
{
    int fd;
    uint32_t pos, hl, o;
    uint8_t file_hash[20];
    struct h58_ctx vh;
    uint8_t calc[20];

    if (flush_for_readback()) {
        return fail("verify: flush failed");
    }

    fd = ls_open_r(path);
    pos = 0;
    hl = 0;

    if (fd < 0) {
        return fail("verify: can't reopen new iTunesDB");
    }
    if (ls_fsize(fd) != (long)expected_len) {
        ls_close(fd);
        return fail("verify: file size mismatch");
    }

    h58_init(&vh, ls_state.options->fwid);

    while (pos < expected_len) {
        uint32_t want = expected_len - pos;
        long got;

        if (want > chunk) {
            want = chunk;
        }
        got = ls_read(fd, ls_state.o_wbuf, (long)want);
        if (got <= 0) {
            ls_close(fd);
            return fail("verify: short read");
        }
        if (pos == 0) {
            if (got < 0x6c || memcmp(ls_state.o_wbuf, "mhbd", 4)) {
                ls_close(fd);
                return fail("verify: no mhbd header");
            }
            hl = read_le32(ls_state.o_wbuf + 4);
            if (hl < 0x6c || hl > expected_len || read_le32(ls_state.o_wbuf + 8) != expected_len ||
                read_le16(ls_state.o_wbuf + 0x30) != 1) {
                ls_close(fd);
                return fail("verify: header length");
            }
            memcpy(file_hash, ls_state.o_wbuf + 0x58, 20);
        }
        h58_upd(&vh, pos, ls_state.o_wbuf, (uint32_t)got);
        if (image != NULL) {
            memcpy(image + pos, ls_state.o_wbuf, (size_t)got);
        }
        pos += (uint32_t)got;
    }

    h58_fin(&vh, calc);
    if (memcmp(calc, ls_state.o_hash, 20)) {
        ls_close(fd);
        /* Reopen from the start using buffered sub-sector reads once. */
        if (chunk > RETRY_BYTES) {
            return 1;
        }
        return fail("verify: data mismatch");
    }
    if (fwid != NULL) {
        if (memcmp(calc, file_hash, 20)) {
            ls_close(fd);
            return fail("verify: signature");
        }
    } else if (!is_zero20(file_hash)) {
        ls_close(fd);
        return fail("verify: unsigned hash non-zero");
    }

    o = hl;

    while (o < expected_len) {
        uint8_t sh[16];
        uint32_t shl, stl;

        if (ls_seek(fd, (long)o) != (long)o || ls_read(fd, sh, 16) != 16 || memcmp(sh, "mhsd", 4)) {
            ls_close(fd);
            return fail("verify: section header");
        }

        shl = read_le32(sh + 4);
        stl = read_le32(sh + 8);
        if (shl < 16 || stl < shl || stl > expected_len - o) {
            ls_close(fd);
            return fail("verify: section length");
        }

        o += stl;
    }

    ls_close(fd);
    if (o != expected_len) {
        return fail("verify: sections don't cover the file");
    }
    return 0;
}
