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

/* More than ten of the longest Layer III frames. */
#define TAIL_BYTES 16384

/* What the first frame tells about the song. */
struct mp3_header {
    uint32_t frames;
    uint32_t bytes; /* From the Xing frame to the end of the last frame */
    uint32_t start_padding;
    uint32_t end_padding;
    uint8_t vbr;
};

/* The eighth-last frame, by following the frames that end exactly at the end of the data. */
static long find_gapless_end(const uint8_t *data, long size)
{
    for (long start = 0; start + 4 <= size; ++start) {
        struct mpeg_hdr first;
        long last[8];
        unsigned count = 0;

        if (data[start] != 0xff) {
            continue;
        }

        first = parse_mpeg_hdr(data + start);
        for (long pos = start; pos + 4 <= size;) {
            struct mpeg_hdr frame = parse_mpeg_hdr(data + pos);

            if (!frame.valid || frame.sr != first.sr || (long)frame.frame_len > size - pos) {
                break;
            }
            last[count++ % 8] = pos;
            pos += (long)frame.frame_len;
            if (pos == size && count >= 8) {
                return last[count % 8];
            }
        }
    }
    return -1;
}

static long read_gapless_end(int fd, long end)
{
    long size = end < TAIL_BYTES ? end : TAIL_BYTES;
    long pos;

    if (ls_seek(fd, end - size) != end - size || ls_read(fd, ls_state.tagbuf, size) != size) {
        return -1;
    }

    pos = find_gapless_end(ls_state.tagbuf, size);
    return pos < 0 ? -1 : end - size + pos;
}

/* Returns where the audio ends. The same read finds the eighth-last frame. */
static long read_tail(int fd, long fsz, struct tags *t, long *gapless_end)
{
    long size = fsz < TAIL_BYTES + 128 ? fsz : TAIL_BYTES + 128;
    const uint8_t *v1 = ls_state.tagbuf + size - 128;
    int tagged;
    long pos;

    *gapless_end = -1;
    if (size < 128 || ls_seek(fd, fsz - size) != fsz - size || ls_read(fd, ls_state.tagbuf, size) != size) {
        return fsz;
    }

    tagged = !memcmp(v1, "TAG", 3);
    pos = find_gapless_end(ls_state.tagbuf, tagged ? size - 128 : size);
    if (pos >= 0) {
        *gapless_end = fsz - size + pos;
    }
    if (!tagged) {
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

/* The LAME tag follows the optional Xing fields. Lavc and Lavf write the same layout. */
static void read_lame_tag(const uint8_t *xing, long size, struct mp3_header *header)
{
    uint32_t fields = at_be32(xing + 4);
    long pos = 8;
    const uint8_t *tag;

    if (fields > 15) {
        return;
    }
    if (fields & 1) {
        pos += 4;
    }
    if (fields & 2) {
        if (pos + 4 <= size) {
            header->bytes = at_be32(xing + pos);
        }
        pos += 4;
    }
    if (fields & 4) {
        pos += 100;
    }
    if (fields & 8) {
        pos += 4;
    }

    tag = xing + pos;
    if (pos + 24 > size || (memcmp(tag, "LAME", 4) && memcmp(tag, "Lavc", 4) && memcmp(tag, "Lavf", 4))) {
        return;
    }
    header->start_padding = (uint32_t)tag[21] << 4 | tag[22] >> 4;
    header->end_padding = (uint32_t)(tag[22] & 15) << 8 | tag[23];
}

static int confirm_frame(const struct mpeg_hdr *frame, const uint8_t *data, long size,
                         struct mp3_header *header)
{
    long xoff = 4 + (long)frame->side_info;

    if (xoff + 12 <= size && (!memcmp(data + xoff, "Xing", 4) || !memcmp(data + xoff, "Info", 4))) {
        long end = (long)frame->frame_len < size ? (long)frame->frame_len : size;

        if (at_be32(data + xoff + 4) & 1u) {
            header->frames = at_be32(data + xoff + 8);
        }
        header->vbr = (uint8_t)(data[xoff] == 'X');
        read_lame_tag(data + xoff, end - xoff, header);
    } else if (54 <= size && !memcmp(data + 36, "VBRI", 4)) {
        header->frames = at_be32(data + 50);
        header->vbr = 1;
    } else if ((long)frame->frame_len + 4 <= size) {
        struct mpeg_hdr next = parse_mpeg_hdr(data + frame->frame_len);

        if (!next.valid || next.sr != frame->sr) {
            return 0;
        }
    }
    return 1;
}

/* Apple's decoder delays the song by 529 samples and takes them from the end padding. */
#define MP3_DECODER_DELAY 529

/* Without usable padding the song keeps every decoded sample. */
static void set_padding(int fd, const struct mp3_header *header, long first, long audio_end, long gapless_end,
                        struct audio_info *ai)
{
    uint32_t padding = header->start_padding + header->end_padding;
    long end = audio_end;

    if (header->end_padding < MP3_DECODER_DELAY || ai->ns <= padding || ai->ns > UINT32_MAX) {
        return;
    }
    if (header->bytes) {
        if (header->bytes > (unsigned long)(audio_end - first)) {
            return; /* cut off */
        }
        end = first + (long)header->bytes;
    }

    /* An APE or lyrics tag separates the last frame from the end of the file. */
    if (end != audio_end) {
        gapless_end = read_gapless_end(fd, end);
    }
    if (gapless_end <= first) {
        return;
    }

    ai->ns -= padding;
    ai->start_padding = header->start_padding;
    ai->end_padding = header->end_padding;
    ai->gapless_bytes = (uint32_t)(gapless_end - first);
}

int read_mp3_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h10[10];
    int fd = open_media(path);
    long fsz, audio_start = 0, audio_end;
    long foff;
    long gapless_end;
    struct mp3_header header = {0};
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

    audio_end = read_tail(fd, fsz, t, &gapless_end);

    /* Look up to 1 MiB past the tag. Overlap windows by more than the
     * longest Layer III frame so the next header can confirm a candidate. */
    foff = -1;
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
            if (!confirm_frame(&cand, ls_state.tagbuf + i, want - i, &header)) {
                continue;
            }
            mh = cand;
            foff = pos + i;
            break;
        }
    }

    if (!mh.valid) {
        finish_tags(fd);
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason),
                  "MP3 no Layer III frames (size=%u start=%u scanned=%u header=%08x)", (unsigned)fsz,
                  (unsigned)audio_start, (unsigned)limit, (unsigned)at_be32(h10));
        return -1;
    }

    abytes = (audio_end > foff) ? (uint64_t)(audio_end - foff) : 0ULL;
    ai->sr = mh.sr;
    if (header.frames > 0) {
        ai->ns = (uint64_t)header.frames * (uint64_t)mh.spf;
        ai->v4_ns = ai->ns;
        ai->ms = (uint32_t)(ai->ns * 1000ULL / mh.sr);
        ai->kbps = ai->ms ? (uint32_t)(abytes * 8ULL / ai->ms) : mh.kbps;
        set_padding(fd, &header, foff, audio_end, gapless_end, ai);
    } else {
        /* Apple's decoder stops at the sample count, so an estimate could end the song early. */
        ai->kbps = mh.kbps;
        ai->ms = mh.kbps ? (uint32_t)(abytes * 8ULL / mh.kbps) : 0u;
        ai->v4_ns = (uint64_t)ai->ms * (uint64_t)mh.sr / 1000ULL;
    }
    finish_tags(fd);
    if (!ai->ms) {
        ai->ms = 1000u;
    }

    ai->filetype = FT_MP3;
    ai->kind = "MPEG audio file";
    ai->vbr = header.vbr;
    ai->mpeg_type = 1;
    ai->is_flac = 0;
    ai->is_audiobook = 0;
    return 0;
}
