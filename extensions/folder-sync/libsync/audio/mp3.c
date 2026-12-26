/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

struct mpeg_hdr {
    uint32_t sr;
    uint32_t kbps;
    uint32_t frame_len;
    uint32_t spf;
    uint32_t side_info;
    int valid;
};

static struct mpeg_hdr parse_mpeg_hdr(const uint8_t *b)
{
    static const uint16_t br_v1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const uint16_t br_v2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const uint16_t sr_tab[4][3] = {
        {11025, 12000, 8000}, /* MPEG 2.5 */
        {0, 0, 0},
        {22050, 24000, 16000}, /* MPEG 2 */
        {44100, 48000, 32000}, /* MPEG 1 */
    };
    struct mpeg_hdr r;
    uint32_t ver;
    uint32_t lay;
    uint32_t bri;
    uint32_t sri;
    uint32_t pad;
    uint32_t chm;

    memset(&r, 0, sizeof(r));
    if (b[0] != 0xffu || (b[1] & 0xe0u) != 0xe0u) {
        return r;
    }

    ver = (b[1] >> 3) & 3u;
    lay = (b[1] >> 1) & 3u;
    bri = (b[2] >> 4) & 15u;
    sri = (b[2] >> 2) & 3u;
    pad = (b[2] >> 1) & 1u;
    chm = (b[3] >> 6) & 3u;
    if (ver == 1 || lay != 1 || bri == 0 || bri == 15 || sri == 3) {
        return r;
    }

    r.sr = sr_tab[ver][sri];
    r.kbps = (ver == 3) ? br_v1[bri] : br_v2[bri];
    r.spf = (ver == 3) ? 1152u : 576u;
    r.frame_len = ((ver == 3 ? 144000u : 72000u) * r.kbps) / r.sr + pad;
    r.side_info = (ver == 3) ? (chm == 3 ? 17u : 32u) : (chm == 3 ? 9u : 17u);
    r.valid = (r.frame_len >= 24u && r.sr > 0u) ? 1 : 0;
    return r;
}

static long read_id3v1(int fd, long fsz, struct tags *t)
{
    uint8_t v1[128];

    if (fsz < 128 || ls_seek(fd, fsz - 128) != fsz - 128 || ls_read(fd, v1, 128) != 128 ||
        memcmp(v1, "TAG", 3)) {
        return fsz;
    }

    at_set_latin1(t, T_TITLE, v1 + 3, 30);
    at_set_latin1(t, T_ARTIST, v1 + 33, 30);
    at_set_latin1(t, T_ALBUM, v1 + 63, 30);
    at_set_latin1(t, T_DATE, v1 + 93, 4);
    if (v1[125] == 0 && v1[126] != 0) {
        at_set_num_pair(t, T_TRACKNUMBER, v1[126], 0);
    }
    if (t->v[T_GENRE] == NULL) {
        const char *gn = at_id3v1_genre(v1[127]);

        if (gn != NULL) {
            at_set_utf8(t, T_GENRE, (const uint8_t *)gn, (uint32_t)strlen(gn));
        }
    }
    return fsz - 128;
}

static int confirm_frame(const struct mpeg_hdr *frame, const uint8_t *data, long size, uint32_t *frames,
                         uint8_t *vbr)
{
    long xoff = 4 + (long)frame->side_info;

    if (xoff + 12 <= size && (!memcmp(data + xoff, "Xing", 4) || !memcmp(data + xoff, "Info", 4))) {
        if (at_be32(data + xoff + 4) & 1u) {
            *frames = at_be32(data + xoff + 8);
        }
        *vbr = (uint8_t)(data[xoff] == 'X');
    } else if (54 <= size && !memcmp(data + 36, "VBRI", 4)) {
        *frames = at_be32(data + 50);
        *vbr = 1;
    } else if ((long)frame->frame_len + 4 <= size) {
        struct mpeg_hdr next = parse_mpeg_hdr(data + frame->frame_len);

        if (!next.valid || next.sr != frame->sr) {
            return 0;
        }
    }
    return 1;
}

int read_mp3_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h10[10];
    int fd = open_media(path);
    long fsz, audio_start = 0, audio_end;
    long foff;
    uint32_t xing_frames;
    uint8_t is_vbr;
    long limit;
    uint64_t abytes;
    struct mpeg_hdr mh = {0};

    if (fd < 0) {
        return -1;
    }

    fsz = ls_fsize(fd);
    if (fsz < 128 || ls_read(fd, h10, 10) != 10) {
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "MP3 %s (size=%d)",
                  fsz >= 0 && fsz < 128 ? "too short" : "header read failed", (int)fsz);
        ls_close(fd);
        return -1;
    }

    /* 1. Leading ID3v2 tag */
    if (!memcmp(h10, "ID3", 3) && h10[3] >= 2 && h10[3] <= 4) {
        uint32_t tsz = at_syncsafe(h10 + 6);
        uint32_t footer = h10[3] == 4 && (h10[5] & 0x10u) ? 10u : 0u;
        audio_start = 10L + (long)tsz + (long)footer;
        if (audio_start >= fsz) {
            audio_start = 0;
        }
        if (tsz <= (uint32_t)fsz - 10) {
            read_mp3_tags(fd, tsz, h10[3], h10[5], t);
        }
    }

    audio_end = read_id3v1(fd, fsz, t);

    /* Look up to 1 MiB past the tag. Overlap windows by more than the
     * longest Layer III frame so the next header can confirm a candidate. */
    foff = -1;
    xing_frames = 0;
    is_vbr = 0;
    limit = audio_end - audio_start;
    if (limit < 0) {
        limit = 0;
    }
    if (limit > 1048576L) {
        limit = 1048576L;
    }

    for (long off = 0; off < limit && !mh.valid; off += 32768) {
        long pos = audio_start + off, want = audio_end - pos;

        if (want > 32768 + 2048) {
            want = 32768 + 2048;
        }
        if (ls_seek(fd, pos) != pos || ls_read(fd, ls_state.tagbuf, want) != want) {
            LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "MP3 read failed at %u",
                      (unsigned)pos);
            ls_close(fd);
            return -1;
        }

        for (long i = 0; i < 32768 && off + i < limit && i + 4 <= want; ++i) {
            struct mpeg_hdr cand;

            if (ls_state.tagbuf[i] != 0xff) {
                continue;
            }
            cand = parse_mpeg_hdr(ls_state.tagbuf + i);
            if (!cand.valid || i + (long)cand.frame_len > want) {
                continue;
            }
            if (!confirm_frame(&cand, ls_state.tagbuf + i, want - i, &xing_frames, &is_vbr)) {
                continue;
            }
            mh = cand;
            foff = pos + i;
            break;
        }
    }

    finish_tags(fd);
    if (!mh.valid) {
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason),
                  "MP3 no Layer III frames (size=%u start=%u scanned=%u header=%08x)", (unsigned)fsz,
                  (unsigned)audio_start, (unsigned)limit, (unsigned)at_be32(h10));
        return -1;
    }

    abytes = (audio_end > foff) ? (uint64_t)(audio_end - foff) : 0ULL;
    ai->sr = mh.sr;
    if (xing_frames > 0) {
        ai->ns = (uint64_t)xing_frames * (uint64_t)mh.spf;
        ai->ms = (uint32_t)(ai->ns * 1000ULL / mh.sr);
        ai->kbps = ai->ms ? (uint32_t)(abytes * 8ULL / ai->ms) : mh.kbps;
    } else {
        ai->kbps = mh.kbps;
        ai->ms = mh.kbps ? (uint32_t)(abytes * 8ULL / mh.kbps) : 0u;
        ai->ns = (uint64_t)ai->ms * (uint64_t)mh.sr / 1000ULL;
    }
    if (!ai->ms) {
        ai->ms = 1000u;
    }

    ai->filetype = FT_MP3;
    ai->kind = "MPEG audio file";
    ai->vbr = is_vbr;
    ai->mpeg_type = 1;
    ai->is_flac = 0;
    ai->is_audiobook = 0;
    return 0;
}
