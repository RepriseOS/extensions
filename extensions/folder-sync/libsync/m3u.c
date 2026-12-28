/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* Resolve separators and dot components without following a path above the volume. */
static int playlist_path(char *out, const char *base, size_t len, const char *line)
{
    memcpy(out, base, len);

    while (*line) {
        const char *start;
        size_t n;

        if (*line == '/' || *line == '\\') {
            ++line;
            continue;
        }

        start = line;
        while (*line && *line != '/' && *line != '\\') {
            ++line;
        }
        n = line - start;
        if (n == 1 && start[0] == '.') {
            continue;
        }
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            if (!len) {
                return 0;
            }
            while (len && out[--len] != '/')
                ;
            continue;
        }
        if (len + n + 2 > PATHMAX) {
            return 0;
        }

        out[len++] = '/';
        memcpy(out + len, start, n);
        len += n;
    }

    out[len] = 0;
    return len != 0;
}

static char *convert_legacy_line(struct playlist_reader *r, const uint8_t *s, size_t len)
{
    static const uint16_t windows[32] = {0x20ac, 0xfffd, 0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021,
                                         0x2c6,  0x2030, 0x160,  0x2039, 0x152,  0xfffd, 0x17d,  0xfffd,
                                         0xfffd, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
                                         0x2dc,  0x2122, 0x161,  0x203a, 0x153,  0xfffd, 0x17e,  0x178};
    size_t out = 0;

    for (size_t j = 0; j < len; ++j) {
        uint32_t c = s[j];

        if (c >= 0x80 && c < 0xa0) {
            c = windows[c - 0x80];
        }
        if (c == 0xfffd || out + 4 > sizeof(r->converted)) {
            return NULL;
        }

        out += utf8_encode((uint8_t *)r->converted + out, c);
    }

    r->converted[out] = 0;
    return r->converted;
}

/* Legacy M3U has no encoding marker. Only fall back to Windows-1252 on
 * invalid UTF-8 lines, never for a BOM or M3U8. */
static char *playlist_text(struct playlist_reader *r, char *line)
{
    const uint8_t *s = (const uint8_t *)line;
    size_t len = strlen(line);

    for (size_t i = 0; i < len;) {
        uint32_t cp;
        unsigned n = utf8_next(s + i, len - i, &cp);

        if (cp == 0xfffd && !(n == 3 && s[i] == 0xef)) {
            return r->legacy ? convert_legacy_line(r, s, len) : NULL;
        }

        i += n;
    }
    return line;
}

static int hex_digit(uint8_t c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }

    c = lowercase(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static char *local_uri(char *s)
{
    char *start, *out;

    if (key_is((uint8_t *)s, 10, "LOCALHOST/")) {
        s += 9;
    }
    if (*s != '/') {
        return NULL;
    }

    start = s;
    out = s;

    while (*s) {
        int hi;
        int lo;

        if (*s != '%') {
            *out++ = *s++;
            continue;
        }

        hi = hex_digit(s[1]);
        if (hi < 0) {
            return NULL;
        }

        lo = hex_digit(s[2]);
        if (lo < 0 || (!hi && !lo)) {
            return NULL;
        }

        *out++ = hi * 16 + lo;
        s += 3;
    }

    *out = 0;
    return start;
}

/* Try the declared location first. For desktop exports retain the complete
 * path below the library root, never guess from a filename or follow a network URL. */
static int playlist_track(struct playlist_reader *r, const struct playlist_source *pl, char *line, int *track)
{
    int absolute;

    if (key_is((uint8_t *)line, 7, "FILE://")) {
        line = local_uri(line + 7);
        if (line == NULL) {
            return 0;
        }
    }
    if (key_is((uint8_t *)line, 7, "/<HDD0>")) {
        line += 7;
    }
    if (lowercase((uint8_t)*line) >= 'a' && lowercase((uint8_t)*line) <= 'z' && line[1] == ':' &&
        (line[2] == '/' || line[2] == '\\')) {
        line += 2;
    }

    for (char *p = line; *p; ++p) {
        if (*p == ':') {
            return 0;
        }
    }

    absolute = *line == '/' || *line == '\\';
    if (!playlist_path(r->path, pl->path, absolute ? 0 : r->dirlen, line)) {
        return 0;
    }
    if (lookup_path(r->idx, path_key(r->path, r->idx->key), track) < 0) {
        return -1;
    }
    if (*track >= 0) {
        return 0;
    }
    if (absolute) {
        for (char *p = r->path + 1; *p; ++p) {
            if (*p != '/' ||
                (!key_is((uint8_t *)p, 7, "/MUSIC/") && !key_is((uint8_t *)p, 11, "/PLAYLISTS/"))) {
                continue;
            }
            return lookup_path(r->idx, path_key(p, r->idx->key), track);
        }
    } else {
        const char *relative = line;

        while (*relative == '.') {
            int n = relative[1] == '.' ? 2 : 1;
            if (relative[n] != '/' && relative[n] != '\\') {
                break;
            }
            relative += n + 1;
        }
        if (key_is((uint8_t *)relative, 6, "MUSIC/") || key_is((uint8_t *)relative, 6, "MUSIC\\") ||
            key_is((uint8_t *)relative, 10, "PLAYLISTS/") || key_is((uint8_t *)relative, 10, "PLAYLISTS\\")) {
            if (playlist_path(r->path, "", 0, relative) &&
                lookup_path(r->idx, path_key(r->path, r->idx->key), track) < 0) {
                return -1;
            }
            if (*track >= 0) {
                return 0;
            }
        }
        if (playlist_path(r->path, "/Music", 6, line)) {
            return lookup_path(r->idx, path_key(r->path, r->idx->key), track);
        }
    }

    return 0;
}

/* Return positive for a playlist to retry, negative for a database error. */
static int playlist_line(struct playlist_reader *r, const struct playlist_source *pl, size_t len)
{
    char *line;
    int track;

    while (len && (r->line[len - 1] == ' ' || r->line[len - 1] == '\t')) {
        --len;
    }
    if (!len) {
        return 0;
    }

    r->line[len] = 0;
    line = r->line;
    if (*line == '#' && (len < 11 || memcmp(line, "#PLAYLIST:", 10))) {
        return 0;
    }

    line = playlist_text(r, line);
    if (line == NULL) {
        ls_diagnostic("skip playlist invalid text | %s", pl->path);
        return 1;
    }
    if (*line == '#') {
        utf8_clean(r->title, sizeof(r->title), line + 10, strlen(line + 10));
        return 0;
    }

    track = -1;
    if (playlist_track(r, pl, line, &track) < 0) {
        return -1;
    }
    if (track < 0 && (*line == ' ' || *line == '\t' || *line == '"')) {
        size_t n;

        while (*line == ' ' || *line == '\t') {
            ++line;
        }
        n = strlen(line);
        if (n >= 2 && *line == '"' && line[n - 1] == '"') {
            line[n - 1] = 0;
            ++line;
        }
        if (*line && playlist_track(r, pl, line, &track) < 0) {
            return -1;
        }
    }
    if (track < 0) {
        ++ls_state.result->unmatched;
        ls_diagnostic("playlist %s | unresolved | %s", pl->path, line);
    } else if (r->count == PL_ITEMS) {
        ls_diagnostic("skip playlist exceeds %d playable entries | %s", PL_ITEMS, pl->path);
        return 1;
    } else {
        r->items[r->count++] = (uint32_t)track;
    }

    return 0;
}

static int consume_lines(struct playlist_reader *r, const struct playlist_source *pl, long start, long n,
                         size_t *length)
{
    size_t len = *length;

    for (long i = start; i < n; ++i) {
        uint8_t c = r->bytes[i];

        if (c == '\n' || c == '\r') {
            int rc = playlist_line(r, pl, len);
            if (rc) {
                return rc;
            }
            len = 0;
        } else if (!c || len + 1 >= sizeof(r->line)) {
            if (c && len && r->line[0] == '#') {
                continue;
            }
            ls_diagnostic("skip playlist %s | %s", c ? "line too long" : "contains NUL", pl->path);
            return 1;
        } else {
            r->line[len++] = (char)c;
        }
    }

    *length = len;
    return 0;
}

static int stream_playlist(struct playlist_reader *r, const struct playlist_source *pl, int fd)
{
    size_t len = 0;

    r->count = 0;
    r->title[0] = 0;
    r->legacy = is_m3u(pl->path) == 4;
    r->dirlen = strlen(pl->path);

    while (r->dirlen && pl->path[--r->dirlen] != '/')
        ;

    for (uint32_t off = 0; off < pl->size;) {
        uint32_t want = pl->size - off;
        long n;
        long i;
        int rc;

        if (want > PLBUF) {
            want = PLBUF;
        }
        n = ls_read(fd, r->bytes, want);
        if (n != (long)want) {
            ls_diagnostic("skip playlist read got=%d expected=%u offset=%u | %s", (int)n, want, off,
                          pl->path);
            return 1;
        }

        i = 0;
        if (!off && n >= 3 && !memcmp(r->bytes, "\xef\xbb\xbf", 3)) {
            r->legacy = 0;
            i = 3;
        }
        rc = consume_lines(r, pl, i, n, &len);
        if (rc) {
            return rc;
        }

        off += want;
    }
    return playlist_line(r, pl, len);
}

int read_m3u(struct playlist_source *pl, struct playlist_reader *r)
{
    int fd;
    int before;
    int rc;

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root, pl->path);
    ls_diagnostic("playlist %s bytes=%u", pl->path, pl->size);
    fd = ls_open_r(ls_state.full_path);
#if defined(__arm__)
    if (fd == LS_MISSING && sync_playlist_alias(ls_state.full_path, sizeof(ls_state.full_path), pl->size)) {
        ls_diagnostic("retry playlist via FAT short name | %s", ls_state.full_path);
        fd = ls_open_r(ls_state.full_path);
    }
#endif
    if (fd < 0) {
        ls_diagnostic("skip playlist open code=%d | %s", fd, pl->path);
        return 1;
    }

    before = ls_state.result->unmatched;
    rc = stream_playlist(r, pl, fd);
    ls_close(fd);
    if (rc) {
        return rc;
    }
    if (pl->existing && !pl->fallback && pl->ntix && !r->count && ls_state.result->unmatched > before) {
        ls_diagnostic("no entries matched, keeping previous playlist | %s", pl->path);
        return 1;
    }
    if (!r->count && pl->member_count) {
        size_t base = r->dirlen;

        while (base && pl->path[base - 1] != '/') {
            --base;
        }
        pl->name = pl->path + base;
        pl->nameln = r->dirlen - base;
        pl->mtime ^= 0x80000000u;
        ls_diagnostic("no playable entries, using folder songs | %s", pl->path);
        ++ls_state.result->folder_playlists;
        return 0;
    }

    pl->members = NULL;
    if (*r->title) {
        size_t len = strlen(r->title);
        char *title;
        NEW(title, len + 1);
        memcpy(title, r->title, len + 1);
        pl->name = title;
        pl->nameln = (int)len;
    }

    pl->ntix = r->count;
    if (r->count) {
        NEW(pl->tix, r->count * sizeof(*pl->tix));
        memcpy(pl->tix, r->items, r->count * sizeof(*pl->tix));
    }

    return 0;
}
