/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* rv_format returns the length written, so check the full path before copying. */
int ls_path(char *out, size_t capacity, const char *base, const char *suffix)
{
    size_t n = strlen(base), m = strlen(suffix);

    if (n >= capacity || m >= capacity - n) {
        return 0;
    }

    memcpy(out, base, n);
    memcpy(out + n, suffix, m + 1);
    return 1;
}

/* Keep the empty Classic library entirely in the reader window. Only the
 * verified import is ever installed, even on the first sync. */
void empty_library(void)
{
    static const struct {
        uint8_t type;
        char tag[5];
    } lists[] = {{1, "mhlt"}, {4, "mhla"}, {3, "mhlp"}, {2, "mhlp"}};

    const unsigned count = sizeof(lists) / sizeof(lists[0]);
    uint8_t *db = ls_state.source.data, *p = db + 244, master_id[8];

    memset(db, 0, WINDOW);
    memcpy(db, "mhbd", 4);
    write_le32(db + 4, 244);
    write_le32(db + 16, 0x30);
    write_le32(db + 20, count);
    new_dbid(db + 0x18);
    new_dbid(db + 0x24);
    new_dbid(db + 0x48);
    new_dbid(master_id);

    for (unsigned i = 0; i < count; ++i) {
        unsigned type = lists[i].type;
        uint8_t *section = p;
        uint8_t *list = section + 96;
        memcpy(section, "mhsd", 4);
        write_le32(section + 4, 96);
        write_le32(section + 12, type);
        memcpy(list, lists[i].tag, 4);
        write_le32(list + 4, 92);
        p = list + 92;
        if (type == 2 || type == 3) {
            uint8_t *pl;

            write_le32(list + 8, 1);
            pl = p;
            memcpy(pl, "mhyp", 4);
            write_le32(pl + 4, 108);
            write_le32(pl + 12, 1);
            pl[20] = 1;
            write_le32(pl + 24, mac_time(ls_state.options->now));
            memcpy(pl + 28, master_id, 8);
            write_le16(pl + 40, 1);
            write_le32(pl + 44, 1);
            memcpy(pl + 0x3c, db + 0x24, 8);
            memcpy(pl + 0x44, master_id, 8);
            p = put_mhod(pl + 108, 1, (const uint8_t *)"iPod", 4, 0);
            write_le32(pl + 8, p - pl);
        }
        write_le32(section + 8, p - section);
    }

    ls_state.source.size = ls_state.source.valid = p - db;
    write_le32(db + 8, ls_state.source.size);
}

/* Play Counts is indexed by the old track order. Stage it only while
 * iTunesDB is absent, so the active DB tells recovery which order won. */
int restore_library(void)
{
    int fd = ls_open_known(ls_state.db_path);
    int staged;

    if (fd < 0 && fd != LS_MISSING) {
        ls_diagnostic("open %s code=%d", ls_state.db_path, fd);
        if (fd == LS_OPEN_LIMIT) {
            return fail("Too many open files. Restart iPod");
        }
        return -1;
    }
    if (fd == LS_MISSING) {
        int backup = ls_open_known(ls_state.backup_path);

        if (backup == LS_MISSING) {
            if (missing_file(ls_state.pending_path) && missing_file(ls_state.counts_path)) {
                return LS_MISSING;
            }
            ls_diagnostic("missing iTunesDB and backup, Play Counts or pending counts present or unreadable");
            return fail("Missing library, check Play Counts");
        }

        ls_diagnostic("restore %s open=%d", ls_state.backup_path, backup);
        if (backup < 0 || ls_close(backup) < 0) {
            return -1;
        }
    }

    staged = ls_open_known(ls_state.pending_path);
    if (staged != LS_MISSING) {
        ls_diagnostic("recover %s open=%d", ls_state.pending_path, staged);
    }
    if (staged >= 0) {
        ls_close(staged);
        if (fd >= 0) {
            if (ls_remove(ls_state.pending_path) < 0) {
                ls_close(fd);
                return -1;
            }
        } else {
            int existing = ls_open_known(ls_state.counts_path);
            if (existing >= 0) {
                ls_close(existing);
                ls_diagnostic("both Play Counts and pending counts present, keeping backup");
                return fail("Conflicting Play Counts");
            }
            if (existing != LS_MISSING || ls_rename(ls_state.pending_path, ls_state.counts_path) < 0) {
                return -1;
            }
        }
    } else if (staged != LS_MISSING) {
        if (fd >= 0) {
            ls_close(fd);
        }
        return -1;
    }
    if (fd == LS_MISSING) {
        if (ls_rename(ls_state.backup_path, ls_state.db_path) < 0) {
            return -1;
        }

        fd = ls_open_known(ls_state.db_path);
        if (fd < 0) {
            return -1;
        }
    }

    return fd;
}

int install_library(int fresh)
{
    struct ls_result *r = ls_state.result;

    ls_state.stage = "install database";
    if (fresh) {
        if (!missing_file(ls_state.db_path) || !missing_file(ls_state.backup_path)) {
            ls_remove(ls_state.new_path);
            return fail("library changed during import");
        }
    } else {
        int close_result = ls_close(ls_state.source.fd);
        ls_state.source.fd = -1;
        if (close_result) {
            return fail("cannot close library");
        }

        if ((ls_remove(ls_state.backup_path) < 0 && !missing_file(ls_state.backup_path)) ||
            ls_rename(ls_state.db_path, ls_state.backup_path) < 0) {
            ls_remove(ls_state.new_path);
            return fail("cannot move the old iTunesDB");
        }
    }
    if (r->playcounts && ls_rename(ls_state.counts_path, ls_state.pending_path) < 0) {
        ls_rename(ls_state.backup_path, ls_state.db_path);
        return fail("cannot stage Play Counts");
    }
    if (ls_rename(ls_state.new_path, ls_state.db_path) < 0) {
        if (fresh) {
            ls_remove(ls_state.new_path);
        } else if (!r->playcounts || ls_rename(ls_state.pending_path, ls_state.counts_path) == 0) {
            ls_rename(ls_state.backup_path, ls_state.db_path);
        }
        return fail("cannot install the new iTunesDB");
    }
    if (r->playcounts) {
        ls_remove(ls_state.pending_path);
    }

    r->wrote = 1;
    return 0;
}
