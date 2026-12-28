/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

/* Title tag, or else the file name without extension (as os.path.splitext: last dot, unless
 * only dots precede it). */
void pick_title(const struct media_file *f, const struct tags *tg, const uint8_t **title, int *titlen,
                int *fromname)
{
    *title = tg->v[T_TITLE];
    *titlen = tg->n[T_TITLE];
    *fromname = 0;
    if (*title == NULL || !*titlen) {
        int l = (int)strlen(f->path), base, dot, k;

        for (base = l; base > 0 && f->path[base - 1] != '/'; --base)
            ;
        for (dot = l - 1; dot > base && f->path[dot] != '.'; --dot)
            ;
        if (dot <= base || f->path[dot] != '.') {
            dot = l;
        } else {
            for (k = base; k < dot && f->path[k] == '.'; ++k)
                ;
            if (k == dot) {
                dot = l;
            }
        }
        *title = (const uint8_t *)f->path + base;
        *titlen = dot - base;
        *fromname = 1;
        if (ls_state.fat_names && l - base <= 12) {
            static uint8_t name[36];
            int pos = 0;
            for (int i = 0; i < *titlen;) {
                uint32_t cp;
                i += filename_next(*title + i, *titlen - i, &cp);
                pos += utf8_encode(name + pos, cp);
            }
            *title = name;
            *titlen = pos;
        }
    }
}

/* Finder writes the location mhod (type 2) last; entries are kept in that form. */
static int last_is_loc(const struct track *t)
{
    uint32_t mo = 0, last = 0, k;

    for (k = 0; k < read_le32(t->h + 12) && mo + 16 <= t->ml; ++k) {
        uint32_t l = read_le32(t->m + mo + 8);

        if (l < 16) {
            break;
        }

        last = read_le32(t->m + mo + 12);
        mo += l;
    }
    return last == 2;
}

static int has_marker(const struct track *t)
{
    return t->hl >= LS_MARK + 16 && !memcmp(t->h + LS_MARK, "RFS1", 4) &&
           read_le16(t->h + LS_MARK + 4) == LS_VER;
}

/* Entries the OS would not resolve, or that come from an older sync, are rebuilt once. */
int needs_rebuild(const struct track *t)
{
    if (!last_is_loc(t)) {
        return 1;
    }
    if (!has_marker(t)) {
        return 1;
    }

    /* an episode with remember-position (0xa6): the OS bootlooped on it after a play */
    if (t->hl > 0xa6 && read_le32(t->h + 24) == M4V_TYPE && t->h[0xa6]) {
        return 1;
    }
    return 0;
}

/* Anything else in the field is from iTunes. */
int has_own_sound_check(const uint8_t *header)
{
    return read_le32(header + 0x4c) == read_le32(header + LS_MARK + 8);
}

uint32_t mhod_len(uint32_t n16)
{
    return 40 + n16;
}

uint8_t *put_mhod(uint8_t *o, uint32_t type, const uint8_t *s8, int n8, int colon)
{
    uint32_t n = u8to16(s8, n8, o + 40, colon);

    memcpy(o, "mhod", 4);
    write_le32(o + 4, 24);
    write_le32(o + 8, 40 + n);
    write_le32(o + 12, type);
    write_le32(o + 16, 0);
    write_le32(o + 20, 0);
    write_le32(o + 24, 1);
    write_le32(o + 28, n);
    write_le32(o + 32, 1);
    write_le32(o + 36, 0);
    return o + 40 + n;
}

static int u16eq(const uint8_t *a, uint32_t an, const uint8_t *b, uint32_t bn)
{
    return an == bn && (!an || !memcmp(a, b, an));
}

/* album id for (album, album artist or artist), new mhia if needed */
int album_for(const uint8_t *al, int aln, const uint8_t *ar, int arn, uint32_t *id)
{
    uint8_t *tk0, *tk1, *k0, *k1, *a, *q;
    uint32_t n0 = u8to16(al, aln, NULL, 0), n1 = u8to16(ar, arn, NULL, 0), len;
    int nm = (aln > 0) + (arn > 0);
    size_t tsave = ls_state.scratch_used;

    TNEW(tk0, n0 + 2);
    TNEW(tk1, n1 + 2);
    u8to16(al, aln, tk0, 0);
    u8to16(ar, arn, tk1, 0);

    for (int i = ls_state.album_buckets[album_bucket(tk0, n0, tk1, n1)]; i >= 0;
         i = ls_state.albums[i].next) {
        if (u16eq(ls_state.albums[i].k[0], ls_state.albums[i].kn[0], tk0, n0) &&
            u16eq(ls_state.albums[i].k[1], ls_state.albums[i].kn[1], tk1, n1)) {
            *id = ls_state.albums[i].id;
            ls_state.scratch_used = tsave;
            return 0;
        }
    }
    if (ls_state.album_count == ls_state.album_capacity) {
        ls_state.scratch_used = tsave;
        return fail("too many albums");
    }

    len = 88 + (aln > 0 ? mhod_len(n0) : 0) + (arn > 0 ? mhod_len(n1) : 0);
    NEW(k0, n0 + 2);
    NEW(k1, n1 + 2);
    memcpy(k0, tk0, n0);
    memcpy(k1, tk1, n1);
    ls_state.scratch_used = tsave;
    NEW(a, len);
    memset(a, 0, 88);
    *id = ls_state.album_top + 1;
    memcpy(a, "mhia", 4);
    write_le32(a + 4, 88);
    write_le32(a + 8, len);
    write_le32(a + 12, nm);
    write_le32(a + 16, *id);
    new_dbid(a + 20);
    write_le32(a + 28, 2);
    q = a + 88;
    if (aln > 0) {
        q = put_mhod(q, 200, al, aln, 0);
    }
    if (arn > 0) {
        q = put_mhod(q, 201, ar, arn, 0);
    }

    ls_state.albums[ls_state.album_count].p = a;
    ls_state.albums[ls_state.album_count].len = len;
    ls_state.albums[ls_state.album_count].id = *id;
    ls_state.albums[ls_state.album_count].k[0] = k0;
    ls_state.albums[ls_state.album_count].kn[0] = n0;
    ls_state.albums[ls_state.album_count].k[1] = k1;
    ls_state.albums[ls_state.album_count].kn[1] = n1;
    album_link(ls_state.album_count++);
    return 0;
}

int needs_art(const struct media_file *f, const struct track *old)
{
    const struct imported *row;

    if (f->cover == NULL) {
        return 0;
    }

    row = old->info;
    if (!(row->flags & LS_F_ART_CHECKED)) {
        return 1;
    }
    if (row->art && !(row->flags & LS_F_TRACK_ART)) {
        return 1;
    }

    return !(row->flags & LS_F_EMBEDDED) && f->cover->stamp != row->stamp;
}

/* The file is the same and its artwork is there, so a new row keeps it. */
static int keeps_artwork(const struct media_file *f, const struct track *old)
{
    return old != NULL && !f->renamed && old->ours && old->info != NULL && old->info->bytes == f->size &&
           old->info->mtime == mac_time(f->mtime) && (old->info->flags & LS_F_ART_CHECKED) &&
           !needs_art(f, old);
}

struct embedded {
    struct cover image;
    uint64_t hash;
    struct embedded *next;
};

static int embedded_cover(struct media_file *f)
{
    uint64_t hash;
    struct embedded **bucket;

    if (!ls_state.picture_size || f->cover == NULL) {
        return 1;
    }
    if (!ls_state.picture_valid) {
        return 0;
    }
    if (ls_state.picture_unsupported && f->cover->path != NULL) {
        ls_diagnostic("unsupported embedded image, using folder cover | %s", f->path);
        return 1;
    }

    hash = ls_state.picture_hash;
    bucket = &ls_state.pictures[(hash ^ ((uintptr_t)f->cover >> 3)) & 255];

    for (struct embedded *p = *bucket; p != NULL; p = p->next) {
        if (p->image.folder == f->cover && p->hash == hash && p->image.size == ls_state.picture_size) {
            f->cover = &p->image;
            return 1;
        }
    }

    struct embedded *p = alloc_persistent(sizeof(*p));

    if (p == NULL) {
        return 0;
    }

    *p = (struct embedded){.hash = hash,
                           .next = *bucket,
                           .image = {.folder = f->cover,
                                     .path = f->path,
                                     .offset = ls_state.picture_offset,
                                     .size = ls_state.picture_size,
                                     .stamp = f->cover->stamp,
                                     .next = ls_state.covers}};
    *bucket = p;
    f->cover = ls_state.covers = &p->image;
    return 1;
}

void artwork_failed(struct media_file *f)
{
    ls_diagnostic("cannot read embedded artwork | %s", f->path);
    ls_state.result->art_error = "Cannot read embedded artwork";
    f->cover = NULL;
}

/* Retry an earlier failed artwork save without rebuilding the track or its history. */
int recover_cover(struct media_file *f)
{
    struct tags tags;
    struct audio_info ai;

    if (!has_ext(f->path, ".flac") && !has_ext(f->path, ".mp3") && !has_ext(f->path, ".m4a") &&
        !has_ext(f->path, ".m4b") && !has_ext(f->path, ".mp4")) {
        return 1;
    }

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root, f->path);
    if (read_audio(ls_state.full_path, &ai, &tags, 1) < 0) {
        return 0;
    }
    return embedded_cover(f);
}

/* Replacements retain identity, history and artwork. Return 1 on import, 0 to skip or -1 on error. */
int make_track(struct media_file *f, uint32_t id, const struct track *old)
{
    struct tags tg;
    struct audio_info ai;
    uint32_t sr = 0, ms, kbps, aid = 0, sound = 0, n, hl = ls_state.tmpl_hl;
    uint64_t ns = 0;
    const uint8_t *title, *ar, *aa;
    int titlen, arn, aan, yl, fromname, kindlen, keep_art;
    uint8_t *h, *q;

    union {
        float f;
        uint32_t u;
    } fsr;
    struct track *t = &ls_state.tracks[ls_state.track_count];

    if (f->video) {
        return make_video(f, id, old);
    }

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root, f->path);
    keep_art = keeps_artwork(f, old);
    if (read_audio(ls_state.full_path, &ai, &tg, !keep_art) < 0) {
        return 0;
    }

    sr = ai.sr;
    ns = ai.ns;
    ms = ai.ms ? ai.ms : (sr ? (uint32_t)(ns * 1000 / sr) : 1000u);
    kbps = ai.kbps ? ai.kbps : (uint32_t)((uint64_t)f->size * 8 / (ms ? ms : 1));
    kindlen = (int)strlen(ai.kind);

    pick_title(f, &tg, &title, &titlen, &fromname);
    ar = tg.v[T_ARTIST];
    arn = tg.n[T_ARTIST];
    if (ar == NULL || !arn) {
        ar = tg.v[T_ALBUMARTIST];
        arn = tg.n[T_ALBUMARTIST];
    }
    if (ar == NULL) {
        arn = 0;
    }

    aa = tg.v[T_ALBUMARTIST];
    aan = tg.n[T_ALBUMARTIST];
    if (aa == NULL || !aan) {
        aa = ar;
        aan = arn;
    }
    if (aa == NULL) {
        aan = 0;
    }

    /* Standard iTunesDB mhods: mhod 4 = track artist (fallback album artist),
     * mhod 22 = album artist (when present). Compatible with album-artists.rvx
     * without repurposing mhod 8 (comment). */
    n = mhod_len(u8to16(title, titlen, NULL, 0)) +
        mhod_len(u8to16((const uint8_t *)f->path, (int)strlen(f->path), NULL, 1)) +
        mhod_len(u8to16((const uint8_t *)ai.kind, kindlen, NULL, 0));

    for (int j = 0; j < NTAGS; ++j) {
        if ((j == T_ALBUM || j == T_GENRE || j == T_COMPOSER) && tg.n[j]) {
            n += mhod_len(u8to16(tg.v[j], tg.n[j], NULL, 0));
        }
    }
    if (arn) {
        n += mhod_len(u8to16(ar, arn, NULL, 0));
    }
    if (aan) {
        n += mhod_len(u8to16(aa, aan, NULL, 0));
    }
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
    if (album_for(tg.v[T_ALBUM], tg.v[T_ALBUM] != NULL ? tg.n[T_ALBUM] : 0, aa, aan, &aid) < 0) {
        return -1;
    }

    memcpy(h, "mhit", 4);
    write_le32(h + 4, hl);
    write_le32(h + 16, id);
    write_le32(h + 20, 1);
    write_le32(h + 24, ai.filetype);
    h[28] = ai.vbr;
    h[29] = ai.mpeg_type;
    write_le32(h + 32, mac_time(f->mtime));
    write_le32(h + 36, f->size);
    write_le32(h + 40, ms);
    write_le32(h + 44, tag_num(tg.v[T_TRACKNUMBER], tg.n[T_TRACKNUMBER], 0));
    n = tag_num(tg.v[T_TRACKTOTAL], tg.n[T_TRACKTOTAL], 0);
    write_le32(h + 48, n ? n : tag_num(tg.v[T_TRACKNUMBER], tg.n[T_TRACKNUMBER], 1));
    yl = tg.v[T_DATE] != NULL ? first_chars(tg.v[T_DATE], tg.n[T_DATE], 4) : 0;
    write_le32(h + 52, tag_num(tg.v[T_DATE], yl, 0));
    write_le32(h + 56, kbps);
    write_le32(h + 60, (sr <= 0xffff ? sr : 0) << 16);
    write_le32(h + 0x5c, tag_num(tg.v[T_DISCNUMBER], tg.n[T_DISCNUMBER], 0));
    write_le32(h + 0x68, mac_time(ls_state.options->now));
    h[0x78] = 1;
    fsr.f = (float)sr;
    write_le32(h + 0x88, fsr.u);
    write_le32(h + 0xb8, ai.start_padding);
    write_le64(h + 0xbc, ns);
    write_le32(h + 0xc8, ai.end_padding);
    write_le32(h + 0xd0, ai.is_audiobook ? 8u : 1u);
    write_le32(h + 0x120, aid);
    memcpy(h + 0x124, ls_state.header + 0x24, 8);
    write_le32(h + 0xf8, ai.gapless_bytes);
    write_le32(h + 0x12c, f->size);
    write_le64(h + 0x134, 0x808080808080ULL);
    write_le32(h + 0x168, 1);
    if (old != NULL && old->hl >= 0x164) {
        /* Keep the play and sync state the iPod and iTunes wrote. */
        static const uint16_t keep[][2] = {{0x10, 4}, {0x1f, 1}, {0x40, 0x1c}, {0x68, 0x10}, {0x79, 1},
                                           {0x7c, 8}, {0x9c, 9}, {0xb2, 1},    {0x160, 4}};
        for (unsigned j = 0; j < sizeof(keep) / sizeof(keep[0]); ++j) {
            memcpy(h + keep[j][0], old->h + keep[j][0], keep[j][1]);
        }
    }

    /* A value from iTunes stays. */
    if (!read_le32(h + 0x4c) || old->own_sound_check) {
        sound = sound_check(&tg, ai.filetype == FT_OPUS);
        write_le32(h + 0x4c, sound);
    }

    /* Match Finder's unplayed, gapless and tail fields. */
    if (!h[0xb2]) {
        h[0xb2] = 2; /* unplayed, unless the old entry said played */
    }

    write_le32(h + 0x100, 1);
    if (hl >= 0x1f8) {
        write_le32(h + 0x1e0, 0x7f);
        write_le32(h + 0x1f4, id + 1);
    }
    if (hl >= LS_MARK + 16) {
        uint32_t fl = 0;

        if (fromname) {
            fl |= LS_F_FNTITLE;
        }
        if (!tg.n[T_ALBUM]) {
            fl |= LS_F_NOALBUM;
        }
        if (!tg.n[T_ARTIST] && !tg.n[T_ALBUMARTIST]) {
            fl |= LS_F_NOARTIST;
        }
        if (keep_art) {
            fl |= old->info->flags & (LS_F_NO_COVER | LS_F_ART_CHECKED | LS_F_TRACK_ART | LS_F_EMBEDDED);
            write_le32(h + LS_MARK + 12, old->info->stamp);
        }
        memcpy(h + LS_MARK, "RFS1", 4);
        write_le16(h + LS_MARK + 4, LS_VER);
        write_le16(h + LS_MARK + 6, fl);
        write_le32(h + LS_MARK + 8, sound);
        if (fl & LS_F_NOALBUM) {
            ++ls_state.result->noalbum;
        }
    }

    q = h + hl;
    q = put_mhod(q, 1, title, titlen, 0);
    n = 1;
    if (arn) {
        q = put_mhod(q, 4, ar, arn, 0);
        ++n;
    }
    if (aan) {
        q = put_mhod(q, 22, aa, aan, 0);
        ++n;
    }
    if (tg.n[T_COMPOSER]) {
        q = put_mhod(q, 12, tg.v[T_COMPOSER], tg.n[T_COMPOSER], 0);
        ++n;
    }
    if (tg.n[T_ALBUM]) {
        q = put_mhod(q, 3, tg.v[T_ALBUM], tg.n[T_ALBUM], 0);
        ++n;
    }
    if (tg.n[T_GENRE]) {
        q = put_mhod(q, 5, tg.v[T_GENRE], tg.n[T_GENRE], 0);
        ++n;
    }

    q = put_mhod(q, 6, (const uint8_t *)ai.kind, kindlen, 0);
    ++n;
    q = put_mhod(q, 2, (const uint8_t *)f->path, (int)strlen(f->path), 1);
    ++n;
    write_le32(h + 8, (uint32_t)(q - h));
    write_le32(h + 12, n);
    if (keep_art) {
        if (old->info->flags & LS_F_EMBEDDED) {
            f->cover = NULL;
        }
    } else if (!embedded_cover(f)) {
        artwork_failed(f);
    }

    return save_row(t, h);
}
