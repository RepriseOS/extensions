/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static int de_cmp(const void *a, const void *b)
{
    const uint8_t *x = (const uint8_t *)((const de_t *)a)->name;
    const uint8_t *y = (const uint8_t *)((const de_t *)b)->name;

    while (*x && *x == *y) {
        ++x;
        ++y;
    }
    return (int)*x - (int)*y;
}

static int is_media_name(const char *n)
{
    return ls_state.scanning_video ? has_ext(n, ".m4v") || has_ext(n, ".mp4") : at_is_audio_ext(n);
}

static int add_file(const char *p, uint32_t size, uint32_t mtime, int ord)
{
    struct file_chunk *c = ls_state.last_chunk;
    struct media_file *e;

    if (c == NULL || c->n == FCHUNK) {
        NEW(c, sizeof(*c));
        c->next = NULL;
        c->n = 0;
        if (ls_state.last_chunk != NULL) {
            ls_state.last_chunk->next = c;
        } else {
            ls_state.first_chunk = c;
        }
        ls_state.last_chunk = c;
    }

    e = &c->e[c->n++];
    e->path = p;
    e->size = size;
    e->mtime = mtime;
    e->old = -1;
    e->renamed = 0;
    e->video = ls_state.scanning_video;
    e->ord = ord;
    ++ls_state.file_count;
    return 0;
}

int compact_files(void)
{
    int k = 0;

    NEW(ls_state.files, (ls_state.file_count + 1) * sizeof(*ls_state.files));

    for (struct file_chunk *c = ls_state.first_chunk; c != NULL; c = c->next) {
        memcpy(ls_state.files + k, c->e, c->n * sizeof(*ls_state.files));
        k += c->n;
    }
    return 0;
}

static int defer_directory(const char *path, int unread)
{
    struct unreadable *dir;

    NEW(dir, sizeof(*dir) + 2 * strlen(path));
    if (unread && !ls_state.scanning_video) {
        ls_state.unread_music = 1;
    }
    dir->units = path_key(path, dir->key);
    dir->next = ls_state.unreadable;
    ls_state.unreadable = dir;
    if (ls_state.in_playlist_root) {
        ls_state.partial_lists = 1;
    } else if (!ls_state.scanning_video) {
        ls_state.partial_music = 1;
    }

    ++ls_state.result->skipped;
    ls_diagnostic("defer folder, preserving previous entries | %s", path);
    return 0;
}

static int scan_cover(struct cover *cover, int start, int rl)
{
    for (int j = start; j < ls_state.entry_count; ++j) {
        const char *name = ls_state.entries[j].name;
        char *path;
        size_t len;

        if (ls_state.entries[j].is_dir || !ls_state.entries[j].size) {
            continue;
        }
        if (!key_is((const uint8_t *)name, strlen(name), "COVER.JPG") &&
            !key_is((const uint8_t *)name, strlen(name), "COVER.JPEG") &&
            !key_is((const uint8_t *)name, strlen(name), "FOLDER.JPG") &&
            !key_is((const uint8_t *)name, strlen(name), "FRONT.JPG") &&
            !key_is((const uint8_t *)name, strlen(name), "ALBUMART.JPG") &&
            !key_is((const uint8_t *)name, strlen(name), "COVER.PNG") &&
            !key_is((const uint8_t *)name, strlen(name), "FOLDER.PNG") &&
            !key_is((const uint8_t *)name, strlen(name), "FRONT.PNG") &&
            !key_is((const uint8_t *)name, strlen(name), "ALBUMART.PNG")) {
            continue;
        }

        len = rl + 2 + strlen(name);
        NEW(path, len);
        LS_FORMAT(path, len, "%s/%s", ls_state.relative_path, name);
        cover->path = path;
        cover->size = ls_state.entries[j].size;
        cover->stamp = (ls_state.entries[j].size ^ ls_state.entries[j].mtime) | 1;
        break;
    }

    return 0;
}

/* FAT may list an 8.3 name in uppercase. The video player requires a lowercase suffix. */
#if !defined(LS_KEEP_EXT_CASE)
static void lower_video_suffix(char *suffix)
{
    for (char *x = suffix; *x; ++x) {
        if (*x >= 'A' && *x <= 'Z') {
            *x += 32;
        }
    }
}
#endif

static void defer_long_playlist(const char *name)
{
    ls_diagnostic("playlist path exceeds 255 bytes | %s/%s", ls_state.relative_path, name);
    if (ls_state.in_playlist_root) {
        ls_state.partial_lists = 1;
    } else {
        ls_state.partial_music = 1;
    }

    ++ls_state.result->deferred_playlists;
}

static int is_playlist_folder(int rl, int depth)
{
    static const char prefix[] = "/MUSIC/PLAYLISTS/";

    if (ls_state.scanning_video) {
        return 0;
    }
    if (ls_state.in_playlist_root && depth > 0) {
        return 1;
    }

    return rl >= (int)sizeof(prefix) &&
           key_is((const uint8_t *)ls_state.relative_path, sizeof(prefix) - 1, prefix);
}

static int scan_files(int start, int rl, int depth)
{
    struct cover *cover = NULL;
    const char **members = NULL;
    int explicit_count = 0, first = 0;

    if (is_playlist_folder(rl, depth)) {
        int count = 0;

        for (int i = start; i < ls_state.entry_count; ++i) {
            if (ls_state.entries[i].is_dir) {
                continue;
            }
            if (is_m3u(ls_state.entries[i].name)) {
                ++explicit_count;
            }
            if (is_media_name(ls_state.entries[i].name)) {
                ++count;
            }
        }
        if (count && explicit_count <= 1) {
            NEW(members, count * sizeof(*members));
        }
    }

    for (int i = start; i < ls_state.entry_count; ++i) {
        const struct ls_dirent *entry = &ls_state.entries[i];
        const char *name = entry->name;
        size_t n = strlen(name);
        char *p;
        int ext;

        if (entry->is_dir) {
            continue;
        }

        ext = ls_state.scanning_video ? 0 : is_m3u(name);
        if (ext) {
            int rc;

            if (rl + 1 + n > 255) {
                members = NULL;
                defer_long_playlist(name);
                continue;
            }

            rc = add_playlist(entry, ext);
            if (rc < 0) {
                return -1;
            }
            if (!rc) {
                members = NULL;
            }
            continue;
        }

        if (!is_media_name(name)) {
            if (!has_ext(name, ".jpg") && !has_ext(name, ".jpeg") && !has_ext(name, ".png")) {
                ls_diagnostic("ignored file type | %s/%s", ls_state.relative_path, name);
            }
            continue;
        }

        if (ls_state.file_count == MAXFILES) {
            ls_diagnostic("file limit %d | %s/%s", MAXFILES, ls_state.relative_path, name);
            return fail("too many files");
        }
        if (rl + 1 + n > 255) {
            ls_diagnostic("skip path exceeds 255 bytes | %s/%s", ls_state.relative_path, name);
            ++ls_state.result->skipped;
            continue;
        }

        NEW(p, rl + n + 2);
        memcpy(p, ls_state.relative_path, rl);
        p[rl] = '/';
        memcpy(p + rl + 1, name, n + 1);
#if !defined(LS_KEEP_EXT_CASE)
        if (ls_state.scanning_video) {
            lower_video_suffix(p + rl + 1 + n - 4);
        }
#endif

        if (!ls_state.scanning_video && cover == NULL) {
            NEW(cover, sizeof(*cover));
            *cover = (struct cover){.next = ls_state.covers};
            ls_state.covers = cover;
            if (scan_cover(cover, start, rl) < 0) {
                return -1;
            }
        }

        if (add_file(p, entry->size, entry->mtime, first + 1) < 0) {
            return -1;
        }

        ls_state.last_chunk->e[ls_state.last_chunk->n - 1].cover = cover;
        ls_state.last_chunk->e[ls_state.last_chunk->n - 1].row = NULL;
        if (members != NULL) {
            members[first] = p;
        }
        ++first;
    }

    if (members != NULL && first && folder_playlist(members, first, explicit_count) < 0) {
        return -1;
    }
    return 0;
}

/* Walk sorted files before descending into sorted subdirectories. */
int scan(int rl, int depth)
{
    struct ls_dirent e;
    int start = ls_state.entry_count;
    size_t tsave = ls_state.scratch_used;
    void *d;
    int entry;

    if (stopped()) {
        return stop_sync();
    }

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root,
              ls_state.relative_path);
    d = ls_opendir(ls_state.full_path);
    if (d == NULL) {
        size_t l;

        dir_failure(ls_state.relative_path);
        if (depth || ls_state.in_playlist_root) {
            return defer_directory(ls_state.relative_path, 1);
        }

        l = strlen(ls_state.relative_path);
        LS_FORMAT(ls_state.result->msg, sizeof(ls_state.result->msg), "can't open %s%.70s",
                  l > 70 ? "..." : "", ls_state.relative_path + (l > 70 ? l - 70 : 0));
        return -1;
    }

    while ((entry = ls_readdir(d, &e)) > 0) {
        size_t n = strlen(e.name);
        char *nm;

        if (e.name[0] == '.') {
            continue;
        }
        if (ls_state.entry_count == MAXDE) {
            ls_closedir(d);
            ls_diagnostic("scan limit %d | %s", MAXDE, ls_state.relative_path);
            return fail("too many entries in one folder");
        }
        if ((nm = alloc_scratch(n + 1)) == NULL) {
            ls_closedir(d);
            return no_memory();
        }

        memcpy(nm, e.name, n + 1);
        e.name = nm;
        ls_state.entries[ls_state.entry_count++] = e;
    }

    ls_closedir(d);
    if (entry < 0) {
        dir_failure(ls_state.relative_path);
        ls_state.entry_count = start;
        ls_state.scratch_used = tsave;
        return depth || ls_state.in_playlist_root ? defer_directory(ls_state.relative_path, 1)
                                                  : fail("directory read failed");
    }

    ls_qsort(ls_state.entries + start, ls_state.entry_count - start, sizeof(*ls_state.entries), de_cmp);
    if (scan_files(start, rl, depth) < 0) {
        return -1;
    }

    for (int i = start; i < ls_state.entry_count; ++i) {
        size_t n = strlen(ls_state.entries[i].name);

        if (!ls_state.entries[i].is_dir) {
            continue;
        }
        if (n >= sizeof(ls_state.relative_path) - rl - 1) {
            return fail("directory path too long");
        }

        ls_state.relative_path[rl] = '/';
        memcpy(ls_state.relative_path + rl + 1, ls_state.entries[i].name, n + 1);
        if (depth >= MAXDEPTH || rl + 1 + n > 255) {
            if (depth >= MAXDEPTH) {
                ls_diagnostic("depth limit %d | %s", MAXDEPTH, ls_state.relative_path);
            } else {
                ls_diagnostic("skip path exceeds 255 bytes | %s", ls_state.relative_path);
            }
            if (defer_directory(ls_state.relative_path, 0) < 0) {
                return -1;
            }
        } else if (scan(rl + 1 + (int)n, depth + 1) < 0) {
            return -1;
        }

        ls_state.relative_path[rl] = 0;
    }

    ls_state.entry_count = start;
    ls_state.scratch_used = tsave;
    return 0;
}
