/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static uint32_t b32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

struct mp4info {
    uint32_t vcodec;
    uint32_t w;
    uint32_t h;
    uint32_t prof;
    uint32_t lvl;
    uint32_t acodec;
};

static void read_sample_entry(const uint8_t *b, long got, uint32_t *sr, struct mp4info *vi)
{
    /* Offset 32 holds the audio sample rate or video dimensions.
     * Visual child boxes start at 86. The first avcC carries the profile and level. */
    uint32_t ty = got >= 8 ? b32(b + 4) : 0;

    if (ty == 0x6d703461) { /* mp4a */
        vi->acodec = ty;
        if (got >= 36) {
            *sr = b32(b + 32) >> 16;
        }
    } else if (ty == 0x61766331 || ty == 0x61766333 || ty == 0x6d703476 || /* avc1 avc3 mp4v */
               ty == 0x68766331 || ty == 0x68657631) {                     /* hvc1 hev1 */
        vi->vcodec = ty;
        if (got >= 36) {
            vi->w = (uint32_t)b[32] << 8 | b[33];
            vi->h = (uint32_t)b[34] << 8 | b[35];
        }
        if (got >= 98 && !memcmp(b + 90, "avcC", 4)) {
            vi->prof = b[95];
            vi->lvl = b[97];
        }
    } else if (ty == 0x61632d33 || ty == 0x65632d33 || ty == 0x616c6163 || /* ac-3 ec-3 alac */
               ty == 0x4f707573 || ty == 0x664c6143 || ty == 0x2e6d7033) { /* Opus fLaC .mp3 */
        if (!vi->acodec) {
            vi->acodec = ty;
        }
    }
}

static int read_mp4(const char *path, uint32_t *ms, uint32_t *sr, struct mp4info *vi)
{
    uint8_t b[100];
    long p = 0, end;
    int fd = open_media(path), moov = 0;

    *ms = 0;
    *sr = 0;
    memset(vi, 0, sizeof(*vi));
    if (fd < 0) {
        return -1;
    }

    end = ls_fsize(fd);

    while (p + 8 <= end) {
        uint64_t l;
        uint32_t hl = 8;

        if (ls_seek(fd, p) != p || ls_read(fd, b, 16) < 8) {
            break;
        }

        l = b32(b);
        if (l == 1) {
            l = (uint64_t)b32(b + 8) << 32 | b32(b + 12);
            hl = 16;
        } else if (l == 0) {
            l = (uint64_t)(end - p);
        }
        if (l < hl || l > (uint64_t)(end - p)) {
            break;
        }
        if (!moov) {
            if (!memcmp(b + 4, "moov", 4)) {
                moov = 1;
                end = p + (long)l;
                p += hl;
                continue;
            }
        } else if (!memcmp(b + 4, "trak", 4) || !memcmp(b + 4, "mdia", 4) || !memcmp(b + 4, "minf", 4) ||
                   !memcmp(b + 4, "stbl", 4)) {
            p += hl;
            continue;
        } else if (!memcmp(b + 4, "mvhd", 4) && l >= 40 && ls_seek(fd, p + 8) == p + 8 &&
                   ls_read(fd, b, 32) == 32) {
            uint64_t ts = b[0] ? b32(b + 20) : b32(b + 12);
            uint64_t d = b[0] ? (uint64_t)b32(b + 24) << 32 | b32(b + 28) : b32(b + 16);
            if (ts) {
                *ms = (uint32_t)(d * 1000 / ts);
            }
        } else if (!memcmp(b + 4, "stsd", 4) && l >= 52 && ls_seek(fd, p + 16) == p + 16) {
            long want = (long)l - 16 > (long)sizeof(b) ? (long)sizeof(b) : (long)l - 16;
            long got = ls_read(fd, b, (int)want);
            read_sample_entry(b, got, sr, vi);
        }
        p += (long)l;
    }

    ls_close(fd);
    return *ms ? 0 : -1;
}

static int is_num(char c)
{
    return c >= '0' && c <= '9';
}

static uint32_t num_at(const char *s, int n, int *i)
{
    uint32_t v = 0;

    while (*i < n && is_num(s[*i]) && v < 100000) {
        v = v * 10 + (uint32_t)(s[(*i)++] - '0');
    }
    return v;
}

/* /TV Shows/<show>/[Season N/]<name>: season and episode from the folder, SnnEnn or a leading
 * number; the rest of the name is the title */
struct tvname {
    const char *show;
    int shown;
    uint32_t season;
    uint32_t episode;
    const char *title;
    int titlen;
};

static void tv_name(const char *path, struct tvname *v)
{
    const char *rel = path + sizeof "/TV Shows";
    const char *last = rel, *dot;
    int n, i;

    memset(v, 0, sizeof(*v));

    for (const char *c = rel; *c; ++c) {
        if (*c == '/') {
            last = c + 1;
        }
    }

    v->show = rel;

    for (v->shown = 0; rel[v->shown] && rel[v->shown] != '/'; v->shown++)
        ;
    if (rel + v->shown + 1 < last) { /* a folder between the show and the file */
        const char *s = rel + v->shown + 1;
        int sl = (int)(last - 1 - s);

        for (i = 0; i < sl && !is_num(s[i]); ++i)
            ;
        if (i < sl) {
            v->season = num_at(s, sl, &i);
        }
    }

    for (dot = last + strlen(last); dot > last && *dot != '.'; --dot)
        ;
    n = (int)(dot - last);
    if (last == rel) {
        v->shown = n; /* no show folder: the name is the show */
    }

    i = 0;

    for (int k = 0; k + 1 < n; ++k) {
        int j = k + 1;
        uint32_t season;

        if ((last[k] != 'S' && last[k] != 's') || !is_num(last[k + 1]) || (k && is_num(last[k - 1]))) {
            continue;
        }

        season = num_at(last, n, &j);
        if (j + 1 >= n || (last[j] != 'E' && last[j] != 'e') || !is_num(last[j + 1])) {
            continue;
        }

        ++j;
        v->episode = num_at(last, n, &j);
        if (!v->season) {
            v->season = season;
        }
        i = j;
        break;
    }
    if (!i && n && is_num(last[0])) {
        v->episode = num_at(last, n, &i);
    }

    while (i < n && (last[i] == ' ' || last[i] == '-' || last[i] == '.' || last[i] == '_')) {
        ++i;
    }
    if (!v->season) {
        v->season = 1;
    }

    v->title = last + i;
    v->titlen = n - i;
    if (!i) {
        v->title = last;
        v->titlen = n;
    }
}

static int not_playable(const char *why)
{
    LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "%s", why);
    return 0;
}

static const char *fourcc(uint32_t v, char *s)
{
    for (int i = 0; i < 4; ++i) {
        char c = (char)(v >> (24 - 8 * i));
        s[i] = c >= 32 && c < 127 ? c : '?';
    }

    s[4] = 0;
    return s;
}

/* The iPod Classic plays H.264 Baseline up to level 3.0 or MPEG-4 Simple, at most 640x480,
 * with AAC sound; a file outside that gets the player's black screen at 0:00 */
static int video_ok(const struct mp4info *vi)
{
    char why[96], cc[5];

    if (!vi->vcodec || !vi->w || !vi->h) {
        return 0;
    }
    if (vi->vcodec != 0x61766331 && vi->vcodec != 0x6d703476) {
        LS_FORMAT(why, sizeof(why), "video codec %s (the iPod plays H.264 avc1 or MPEG-4 mp4v)",
                  fourcc(vi->vcodec, cc));
        return not_playable(why);
    }
    if (vi->w > 640 || vi->h > 480) {
        LS_FORMAT(why, sizeof(why), "%ux%u (the iPod plays up to 640x480)", (unsigned)vi->w, (unsigned)vi->h);
        return not_playable(why);
    }
    if (vi->vcodec == 0x61766331 && vi->prof != 66) {
        LS_FORMAT(why, sizeof(why), "H.264 profile %u (the iPod plays Baseline, 66)", (unsigned)vi->prof);
        return not_playable(why);
    }
    if (vi->vcodec == 0x61766331 && vi->lvl > 30) {
        LS_FORMAT(why, sizeof(why), "H.264 level %u.%u, above 3.0: may not play", (unsigned)vi->lvl / 10,
                  (unsigned)vi->lvl % 10);
        return not_playable(why);
    }
    if (vi->acodec && vi->acodec != 0x6d703461) {
        LS_FORMAT(why, sizeof(why), "sound %s (the iPod plays AAC with video): silent",
                  fourcc(vi->acodec, cc));
        return not_playable(why);
    }

    return 1;
}

/* One if imported, zero if skipped, negative on failure. */
int make_video(const struct media_file *f, uint32_t id, const struct track *old)
{
    struct tvname v;
    struct mp4info vi;
    char album[PATHMAX], epid[16], title[24];
    uint32_t ms, sr, aid = 0, n, hl = ls_state.tmpl_hl;
    int albn, epn, ttn;
    const uint8_t *tt;
    uint8_t *h, *q;

    union {
        float f;
        uint32_t u;
    } fsr;
    struct track *t = &ls_state.tracks[ls_state.track_count];
    static const char ftype[] = "MPEG-4 video file";

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root, f->path);
    if (read_mp4(ls_state.full_path, &ms, &sr, &vi) < 0) {
        return 0;
    }
    if (sr > 48000) {
        return not_playable("audio rate above 48000 Hz");
    }
    if (!video_ok(&vi)) {
        return 0;
    }

    tv_name(f->path, &v);
    if (!v.episode) {
        v.episode = (uint32_t)f->ord; /* no number in the name: its place in the folder */
    }

    tt = (const uint8_t *)v.title;
    ttn = v.titlen;
    if (!ttn) {
        ttn = LS_FORMAT(title, sizeof(title), "Episode %u", (unsigned)v.episode);
        tt = (const uint8_t *)title;
    }

    albn = LS_FORMAT(album, sizeof(album), "%.*s, Season %u", v.shown, v.show, (unsigned)v.season);
    if (albn >= (int)sizeof(album)) {
        albn = sizeof(album) - 1;
    }

    epn = LS_FORMAT(epid, sizeof(epid), "S%02uE%02u", (unsigned)v.season, (unsigned)v.episode);
    if (epn < 0 || epn >= (int)sizeof(epid)) {
        return 0;
    }
    if (album_for((const uint8_t *)album, albn, (const uint8_t *)v.show, v.shown, &aid) < 0) {
        return -1;
    }

    n = mhod_len(u8to16(tt, ttn, NULL, 0)) + 2 * mhod_len(u8to16((const uint8_t *)v.show, v.shown, NULL, 0)) +
        mhod_len(u8to16((const uint8_t *)album, albn, NULL, 0)) + mhod_len(2 * (uint32_t)epn) +
        mhod_len(2 * (sizeof(ftype) - 1)) +
        mhod_len(u8to16((const uint8_t *)f->path, (int)strlen(f->path), NULL, 1));
    if (ls_state.stage_rows) {
        TNEW(h, hl + n);
    } else {
        NEW(h, hl + n);
    }

    memset(h, 0, hl);
    if (old == NULL) {
        uint8_t dbid[8];
        new_dbid(dbid);
        memcpy(h + 0x70, dbid, 8);
    }

    memcpy(h, "mhit", 4);
    write_le32(h + 4, hl);
    write_le32(h + 16, id);
    write_le32(h + 20, 1);
    write_le32(h + 24, M4V_TYPE);
    write_le32(h + 32, mac_time(f->mtime));
    write_le32(h + 36, f->size);
    write_le32(h + 40, ms);
    write_le32(h + 44, v.episode);
    write_le32(h + 56, (uint32_t)((uint64_t)f->size * 8 / (ms ? ms : 1)));
    write_le32(h + 60, (sr <= 0xffff ? sr : 0) << 16);
    write_le32(h + 0x68, mac_time(ls_state.options->now));
    h[0x78] = 1;
    fsr.f = (float)sr;
    write_le32(h + 0x88, fsr.u);
    h[0xb1] = 1; /* video */
    write_le32(h + 0xd0, MT_TVSHOW);
    write_le32(h + 0xd4, v.season);
    write_le32(h + 0xd8, v.episode);
    write_le32(h + 0x120, aid);
    memcpy(h + 0x124, ls_state.header + 0x24, 8);
    write_le32(h + 0x12c, f->size);
    write_le32(h + 0x168, 1);
    if (old != NULL && old->hl >= 0x164) {
        static const uint16_t keep[][2] = {{0x10, 4}, {0x1f, 1}, {0x40, 0x1c}, {0x68, 0x10}, {0x79, 1},
                                           {0x7c, 8}, {0x9c, 9}, {0xb2, 1},    {0x160, 4}};
        for (unsigned j = 0; j < sizeof(keep) / sizeof(keep[0]); ++j) {
            memcpy(h + keep[j][0], old->h + keep[j][0], keep[j][1]);
        }
    }
    if (!h[0xb2]) {
        h[0xb2] = 2;
    }

    write_le32(h + 0x100, 1);
    if (hl >= 0x1f8) {
        write_le32(h + 0x1e0, 0x7f);
        write_le32(h + 0x1f4, id + 1);
    }
    if (hl >= LS_MARK + 16) {
        memcpy(h + LS_MARK, "RFS1", 4);
        write_le16(h + LS_MARK + 4, LS_VER);
        write_le32(h + LS_MARK + 8, ls_state.options->now);
    }

    /* as iTunes writes an episode; 19 and 20 feed the TV Shows menus */
    q = h + hl;
    q = put_mhod(q, 1, tt, ttn, 0);
    q = put_mhod(q, 4, (const uint8_t *)v.show, v.shown, 0);
    q = put_mhod(q, 3, (const uint8_t *)album, albn, 0);
    q = put_mhod(q, 19, (const uint8_t *)v.show, v.shown, 0);
    q = put_mhod(q, 20, (const uint8_t *)epid, epn, 0);
    q = put_mhod(q, 6, (const uint8_t *)ftype, sizeof(ftype) - 1, 0);
    q = put_mhod(q, 2, (const uint8_t *)f->path, (int)strlen(f->path), 1);
    write_le32(h + 8, (uint32_t)(q - h));
    write_le32(h + 12, 7);
    return save_row(t, h);
}
