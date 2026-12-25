/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */
/* Multi-format audio metadata and duration readers for libsync:
 *   .flac              (Vorbis comments + STREAMINFO, via read_flac)
 *   .m4a, .m4b, .mp4   (MP4/AAC/ALAC: moov/mvhd, stsd, udta/meta/ilst)
 *   .mp3               (ID3v2.2/2.3/2.4 + ID3v1 + MPEG frame / Xing / VBRI)
 *   .wav               (RIFF WAVE: fmt, data, LIST/INFO, optional id3)
 *   .aif, .aiff, .aifc (FORM AIFF/AIFC: COMM 80-bit sr, NAME/AUTH, optional ID3)
 *
 * Included by libsync.c. The last 16 KiB of tagbuf holds per-file UTF-8 strings. */

#ifndef FOLDERSYNC_AUDIO_TAGS_H
#define FOLDERSYNC_AUDIO_TAGS_H

#define AT_POOL_CAP  16384u
#define AT_RAW_CAP (tagbuf_cap - AT_POOL_CAP)
#define AT_POOL_BASE AT_RAW_CAP

#define FT_FLAC 0x464c4143u /* 'FLAC' */
#define FT_M4A  0x4d344120u /* 'M4A ' */
#define FT_M4B  0x4d344220u /* 'M4B ' */
#define FT_MP3  0x4d503320u /* 'MP3 ' */
#define FT_WAV  0x57415620u /* 'WAV ' */
#define FT_AIFF 0x41494646u /* 'AIFF' */

struct audio_info {
    uint32_t sr;
    uint64_t ns;
    uint32_t ms;
    uint32_t kbps;
    uint32_t filetype;
    const char *kind;
    uint8_t vbr;
    uint8_t mpeg_type;
    uint8_t is_flac;
    uint8_t is_audiobook;
};

static uint32_t at_pool_used;

static void at_pool_reset(void)
{
    at_pool_used = 0;
}

static uint8_t *at_pool_alloc(uint32_t n)
{
    if (n > AT_POOL_CAP - at_pool_used)
        return NULL;
    uint8_t *p = tagbuf + AT_POOL_BASE + at_pool_used;
    at_pool_used += n;
    return p;
}

static uint16_t at_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t at_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t at_be64(const uint8_t *p)
{
    return ((uint64_t)at_be32(p) << 32) | at_be32(p + 4);
}

static uint32_t at_syncsafe(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7fu) << 21) | ((uint32_t)(p[1] & 0x7fu) << 14) |
           ((uint32_t)(p[2] & 0x7fu) << 7) | (uint32_t)(p[3] & 0x7fu);
}

static void at_set_utf8(struct tags *t, int idx, const uint8_t *s, uint32_t n)
{
    if (idx < 0 || idx >= NTAGS || t->v[idx] || !s)
        return;
    while (n > 0 && s[n - 1] == 0) n--;
    if (!n) return;
    uint8_t *dst = at_pool_alloc(n);
    if (!dst) return;
    LS_MEMCPY(dst, s, n);
    t->v[idx] = dst;
    t->n[idx] = (int)n;
}

static void at_set_latin1(struct tags *t, int idx, const uint8_t *s, uint32_t n)
{
    if (idx < 0 || idx >= NTAGS || t->v[idx] || !s)
        return;
    while (n > 0 && (s[n - 1] == 0 || s[n - 1] == ' ')) n--;
    if (!n) return;
    uint32_t out_n = 0;
    for (uint32_t i = 0; i < n; i++)
        out_n += (s[i] < 0x80u) ? 1u : 2u;
    uint8_t *dst = at_pool_alloc(out_n);
    if (!dst) return;
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c < 0x80u) {
            dst[k++] = c;
        } else {
            dst[k++] = (uint8_t)(0xc0u | (c >> 6));
            dst[k++] = (uint8_t)(0x80u | (c & 0x3fu));
        }
    }
    t->v[idx] = dst;
    t->n[idx] = (int)k;
}

static void at_set_utf16(struct tags *t, int idx, const uint8_t *s, uint32_t n, int be)
{
    if (idx < 0 || idx >= NTAGS || t->v[idx] || !s || n < 2)
        return;
    if (be < 0) {
        if (s[0] == 0xfeu && s[1] == 0xffu) { be = 1; s += 2; n -= 2; }
        else if (s[0] == 0xffu && s[1] == 0xfeu) { be = 0; s += 2; n -= 2; }
        else be = 0;
    }
    n &= ~1u;
    uint32_t max_out = (n / 2u) * 3u + 4u;
    if (max_out > AT_POOL_CAP - at_pool_used)
        max_out = AT_POOL_CAP - at_pool_used;
    if (max_out < 4u) return;
    uint8_t *dst = tagbuf + AT_POOL_BASE + at_pool_used;
    uint32_t k = 0;
    for (uint32_t i = 0; i + 2 <= n && k + 4 <= max_out; i += 2) {
        uint32_t u = be ? ((uint32_t)s[i] << 8) | s[i + 1]
                        : (uint32_t)s[i] | ((uint32_t)s[i + 1] << 8);
        if (u == 0) break;
        if (u >= 0xd800u && u <= 0xdbffu && i + 4 <= n) {
            uint32_t u2 = be ? ((uint32_t)s[i + 2] << 8) | s[i + 3]
                             : (uint32_t)s[i + 2] | ((uint32_t)s[i + 3] << 8);
            if (u2 >= 0xdc00u && u2 <= 0xdfffu) {
                u = 0x10000u + (((u - 0xd800u) << 10) | (u2 - 0xdc00u));
                i += 2;
            }
        }
        k += utf8_encode(dst + k, u);
    }
    if (!k) return;
    at_pool_used += k;
    t->v[idx] = dst;
    t->n[idx] = (int)k;
}

static void at_set_num_pair(struct tags *t, int idx, uint32_t a, uint32_t b)
{
    char tmp[32];
    int len;
    if (!a || t->v[idx]) return;
    if (b) len = LS_SNPRINTF(tmp, sizeof tmp, "%u/%u", (unsigned)a, (unsigned)b);
    else len = LS_SNPRINTF(tmp, sizeof tmp, "%u", (unsigned)a);
    if (len > 0) at_set_utf8(t, idx, (const uint8_t *)tmp, (uint32_t)len);
}

static const char *at_id3v1_genre(uint32_t g)
{
    static const char *const genres[] = {
        "Blues","Classic Rock","Country","Dance","Disco","Funk","Grunge","Hip-Hop",
        "Jazz","Metal","New Age","Oldies","Other","Pop","R&B","Rap",
        "Reggae","Rock","Techno","Industrial","Alternative","Ska","Death Metal","Pranks",
        "Soundtrack","Euro-Techno","Ambient","Trip-Hop","Vocal","Jazz+Funk","Fusion","Trance",
        "Classical","Instrumental","Acid","House","Game","Sound Clip","Gospel","Noise",
        "Alt. Rock","Bass","Soul","Punk","Space","Meditative","Instrumental Pop","Instrumental Rock",
        "Ethnic","Gothic","Darkwave","Techno-Industrial","Electronic","Pop-Folk","Eurodance","Dream",
        "Southern Rock","Comedy","Cult","Gangsta","Top 40","Christian Rap","Pop/Funk","Jungle",
        "Native American","Cabaret","New Wave","Psychedelic","Rave","Showtunes","Trailer","Lo-Fi",
        "Tribal","Acid Punk","Acid Jazz","Polka","Retro","Musical","Rock & Roll","Hard Rock",
        "Folk","Folk-Rock","National Folk","Swing","Fast Fusion","Bebop","Latin","Revival",
        "Celtic","Bluegrass","Avantgarde","Gothic Rock","Progressive Rock","Psychedelic Rock","Symphonic Rock","Slow Rock",
        "Big Band","Chorus","Easy Listening","Acoustic","Humour","Speech","Chanson","Opera",
        "Chamber Music","Sonata","Symphony","Booty Bass","Primus","Porn Groove","Satire","Slow Jam",
        "Club","Tango","Samba","Folklore","Ballad","Power Ballad","Rhythmic Soul","Freestyle",
        "Duet","Punk Rock","Drum Solo","A Cappella","Euro-House","Dance Hall","Goa","Drum & Bass",
        "Club-House","Hardcore","Terror","Indie","BritPop","Afro-Punk","Polsk Punk","Beat",
        "Christian Gangsta Rap","Heavy Metal","Black Metal","Crossover","Contemporary Christian","Christian Rock","Merengue","Salsa",
        "Thrash Metal","Anime","JPop","Synthpop"
    };
    return g < sizeof(genres) / sizeof(genres[0]) ? genres[g] : NULL;
}

static int at_is_audio_ext(const char *n)
{
    return has_ext(n, ".opus") || has_ext(n, ".ogg") || has_ext(n, ".oga") ||
           has_ext(n, ".wv") || has_ext(n, ".flac") || has_ext(n, ".m4a") || has_ext(n, ".m4b") ||
           has_ext(n, ".mp4") || has_ext(n, ".mp3") || has_ext(n, ".wav") ||
           has_ext(n, ".aiff") || has_ext(n, ".aif") || has_ext(n, ".aifc") || has_ext(n, ".afc");
}

/* ---------------- ID3v2 parser (shared by MP3, WAV id3, AIFF ID3) ---------------- */
static void at_parse_id3v2_buf(const uint8_t *buf, uint32_t len, uint8_t ver, uint8_t flags,
                               struct tags *t)
{
    uint32_t pos = 0;
    if (ver == 3 && (flags & 0x40u) && len >= 4) {
        uint32_t ext = at_be32(buf);
        if (ext > len - 4) return;
        pos += 4 + ext;
    } else if (ver == 4 && (flags & 0x40u) && len >= 4) {
        uint32_t ext = at_syncsafe(buf);
        if (ext >= 6 && ext <= len) pos += ext;
    }

    int hdr_sz = (ver == 2) ? 6 : 10;
    while (pos + (uint32_t)hdr_sz <= len) {
        const uint8_t *fh = buf + pos;
        if (fh[0] == 0) break;
        uint32_t fsz;
        if (ver == 2) {
            fsz = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
        } else if (ver == 4) {
            fsz = at_syncsafe(fh + 4);
            if (pos + 10 + fsz > len) fsz = at_be32(fh + 4);
        } else {
            fsz = at_be32(fh + 4);
        }
        pos += (uint32_t)hdr_sz;
        if (fsz == 0 || fsz > len - pos) break;

        int tidx = -1;
        if (ver == 2) {
            if (!LS_MEMCMP(fh, "TT2", 3)) tidx = T_TITLE;
            else if (!LS_MEMCMP(fh, "TP1", 3)) tidx = T_ARTIST;
            else if (!LS_MEMCMP(fh, "TAL", 3)) tidx = T_ALBUM;
            else if (!LS_MEMCMP(fh, "TP2", 3)) tidx = T_ALBUMARTIST;
            else if (!LS_MEMCMP(fh, "TCO", 3)) tidx = T_GENRE;
            else if (!LS_MEMCMP(fh, "TCM", 3)) tidx = T_COMPOSER;
            else if (!LS_MEMCMP(fh, "TYE", 3)) tidx = T_DATE;
            else if (!LS_MEMCMP(fh, "TRK", 3)) tidx = T_TRACKNUMBER;
            else if (!LS_MEMCMP(fh, "TPA", 3)) tidx = T_DISCNUMBER;
        } else {
            if (!LS_MEMCMP(fh, "TIT2", 4)) tidx = T_TITLE;
            else if (!LS_MEMCMP(fh, "TPE1", 4)) tidx = T_ARTIST;
            else if (!LS_MEMCMP(fh, "TALB", 4)) tidx = T_ALBUM;
            else if (!LS_MEMCMP(fh, "TPE2", 4)) tidx = T_ALBUMARTIST;
            else if (!LS_MEMCMP(fh, "TCON", 4)) tidx = T_GENRE;
            else if (!LS_MEMCMP(fh, "TCOM", 4)) tidx = T_COMPOSER;
            else if (!LS_MEMCMP(fh, "TYER", 4) || !LS_MEMCMP(fh, "TDRC", 4)) tidx = T_DATE;
            else if (!LS_MEMCMP(fh, "TRCK", 4)) tidx = T_TRACKNUMBER;
            else if (!LS_MEMCMP(fh, "TPOS", 4)) tidx = T_DISCNUMBER;
        }

        if (tidx >= 0 && !t->v[tidx] && fsz >= 2) {
            const uint8_t *d = buf + pos;
            uint32_t dl = fsz;
            if (ver == 4 && (fh[9] & 0x01u) && dl >= 4) { d += 4; dl -= 4; } /* data length indicator */
            if (dl >= 2) {
                uint8_t enc = d[0];
                d++; dl--;
                if (enc == 0) at_set_latin1(t, tidx, d, dl);
                else if (enc == 1) at_set_utf16(t, tidx, d, dl, -1);
                else if (enc == 2) at_set_utf16(t, tidx, d, dl, 1);
                else if (enc == 3) at_set_utf8(t, tidx, d, dl);

                /* Expand numeric ID3v1 genre syntax like "(17)" or "17". */
                if (tidx == T_GENRE && t->v[T_GENRE] && t->n[T_GENRE] > 0) {
                    const uint8_t *gs = t->v[T_GENRE];
                    int gn = t->n[T_GENRE];
                    if (gs[0] == '(' && gn >= 3 && gs[1] >= '0' && gs[1] <= '9') {
                        uint32_t num = 0;
                        int j = 1;
                        while (j < gn && gs[j] >= '0' && gs[j] <= '9')
                            num = num * 10u + (uint32_t)(gs[j++] - '0');
                        if (j < gn && gs[j] == ')') {
                            if (j + 1 < gn) {
                                t->v[T_GENRE] = gs + j + 1;
                                t->n[T_GENRE] = gn - (j + 1);
                            } else {
                                const char *gname = at_id3v1_genre(num);
                                if (gname) {
                                    t->v[T_GENRE] = (const uint8_t *)gname;
                                    t->n[T_GENRE] = (int)LS_STRLEN(gname);
                                }
                            }
                        }
                    }
                }
            }
        }
        pos += fsz;
    }
}

/* The ID3 frame length can exceed the tag scratch by several MiB. Keep
 * the text pool at the end of tagbuf intact while walking the frame headers. */
static void read_mp3_tags(int fd, uint32_t length, uint8_t ver, uint8_t flags,
                          struct tags *tags)
{
    struct reader input = {
        .fd = fd, .size = 10 + length, .data = aligned_buffer(tagbuf)};
    uint32_t pos = 10, header = ver == 2 ? 6 : 10;
    if (ver >= 3 && (flags & 0x40)) {
        const uint8_t *ext = window_at(&input, pos, 4);
        if (!ext)
            return;
        uint32_t bytes = ver == 3 ? at_be32(ext) : at_syncsafe(ext);
        if (bytes > length)
            return;
        pos += bytes;
        if (ver == 3)
            pos += 4;
    }
    for (unsigned i = 0; i < 4096 && pos + header <= input.size; i++) {
        const uint8_t *frame = window_at(&input, pos, header);
        if (!frame || !frame[0])
            break;
        uint32_t left = input.size - pos - header;
        uint32_t size;
        if (ver == 2)
            size = ((uint32_t)frame[3] << 16) | at_be16(frame + 4);
        else if (ver == 4 && at_syncsafe(frame + 4) <= left)
            size = at_syncsafe(frame + 4);
        else
            size = at_be32(frame + 4);
        if (!size || size > left)
            break;

        if (frame[0] == 'T' && size <= WINDOW - header) {
            frame = window_at(&input, pos, header + size);
            if (!frame)
                return;
            at_parse_id3v2_buf(frame, header + size, ver, 0, tags);
        } else if (!picture_size && ((ver >= 3 && !LS_MEMCMP(frame, "APIC", 4)) ||
                                     (ver == 2 && !LS_MEMCMP(frame, "PIC", 3)))) {
            uint32_t prefix = size < WINDOW ? size : WINDOW;
            const uint8_t *data = window_at(&input, pos + header, prefix);
            if (!data)
                return;
            for (uint32_t k = 0; k + 3 <= prefix; k++) {
                if (LS_MEMCMP(data + k, "\xff\xd8\xff", 3) &&
                    LS_MEMCMP(data + k, "\x89PN", 3))
                    continue;
                picture_offset = pos + header + k;
                picture_size = size - k;
                break;
            }
        }
        pos += header + size;
    }
}

/* ---------------- MP4 / M4A / M4B (AAC & ALAC) ---------------- */
struct mp4_ctx {
    int fd;
    long fsz;
    uint32_t sr;
    uint32_t ms;
    uint32_t avg_bps;
    int is_alac, supported, audio_entry, saw_moov, saw_stsd;
    uint32_t entry_type, media_scale, media_ms;
    uint64_t ticks;
    unsigned bits, channels;
    struct tags *t;
};

static int mp4_read_hdr(int fd, long pos, long end, uint64_t *box_end, uint64_t *hdr_len,
                        uint8_t fourcc[4])
{
    uint8_t h[8];
    if (pos >= end || end - pos < 8) return 0;
    if (ls_seek(fd, pos) != pos || ls_read(fd, h, 8) != 8) return 0;
    uint32_t s32 = at_be32(h);
    LS_MEMCPY(fourcc, h + 4, 4);
    if (s32 == 1) {
        uint8_t ext[8];
        if (end - pos < 16 || ls_read(fd, ext, 8) != 8) return 0;
        uint64_t s64 = at_be64(ext);
        if (s64 < 16 || s64 > (uint64_t)(end - pos)) return 0;
        *hdr_len = 16;
        *box_end = (uint64_t)pos + s64;
        return 1;
    }
    if (s32 == 0) {
        *hdr_len = 8;
        *box_end = (uint64_t)end;
        return 1;
    }
    if (s32 < 8 || (uint64_t)s32 > (uint64_t)(end - pos)) return 0;
    *hdr_len = 8;
    *box_end = (uint64_t)pos + s32;
    return 1;
}

static void mp4_parse_ilst(struct mp4_ctx *c, long pos, long end)
{
    int guard = 0;
    while (end - pos >= 8 && guard++ < 256) {
        uint64_t bend, hlen;
        uint8_t fcc[4];
        if (!mp4_read_hdr(c->fd, pos, end, &bend, &hlen, fcc)) break;
        long ipos = pos + (long)hlen, iend = (long)bend;
        pos = iend;

        int tidx = -1, kind = 0; /* kind: 0=utf8, 1=trkn, 2=disk, 3=gnre */
        if (!LS_MEMCMP(fcc, "\xa9" "nam", 4)) tidx = T_TITLE;
        else if (!LS_MEMCMP(fcc, "\xa9" "ART", 4)) tidx = T_ARTIST;
        else if (!LS_MEMCMP(fcc, "\xa9" "alb", 4)) tidx = T_ALBUM;
        else if (!LS_MEMCMP(fcc, "aART", 4)) tidx = T_ALBUMARTIST;
        else if (!LS_MEMCMP(fcc, "\xa9" "gen", 4)) tidx = T_GENRE;
        else if (!LS_MEMCMP(fcc, "gnre", 4)) { tidx = T_GENRE; kind = 3; }
        else if (!LS_MEMCMP(fcc, "\xa9" "wrt", 4)) tidx = T_COMPOSER;
        else if (!LS_MEMCMP(fcc, "\xa9" "day", 4)) tidx = T_DATE;
        else if (!LS_MEMCMP(fcc, "trkn", 4)) { tidx = T_TRACKNUMBER; kind = 1; }
        else if (!LS_MEMCMP(fcc, "disk", 4)) { tidx = T_DISCNUMBER; kind = 2; }
        int cover = !LS_MEMCMP(fcc, "covr", 4);
        if (!cover && tidx < 0) continue;

        /* Find inner 'data' atom. */
        while (ipos + 16 <= iend) {
            uint64_t dbend, dhlen;
            uint8_t dfcc[4];
            if (!mp4_read_hdr(c->fd, ipos, iend, &dbend, &dhlen, dfcc)) break;
            long dpos = ipos + (long)dhlen, dend = (long)dbend;
            ipos = dend;
            if (LS_MEMCMP(dfcc, "data", 4) || dend - dpos < 8) continue;
            long plen = dend - (dpos + 8);
            if (cover) {
                if (plen > 0) {
                    picture_offset = dpos + 8;
                    picture_size = plen;
                }
                break;
            }
            if (plen <= 0 || plen > 4096) continue;
            uint8_t tmp[8];
            if (ls_seek(c->fd, dpos) != dpos || ls_read(c->fd, tmp, 8) != 8) break;
            if ((uint32_t)plen > AT_RAW_CAP) plen = (long)AT_RAW_CAP;
            if (ls_read(c->fd, tagbuf, plen) != plen) break;
            if (kind == 0) {
                at_set_utf8(c->t, tidx, tagbuf, (uint32_t)plen);
            } else if (kind == 1 && plen >= 6) {
                at_set_num_pair(c->t, T_TRACKNUMBER, at_be16(tagbuf + 2), at_be16(tagbuf + 4));
            } else if (kind == 2 && plen >= 4) {
                at_set_num_pair(c->t, T_DISCNUMBER, at_be16(tagbuf + 2), 0);
            } else if (kind == 3 && plen >= 2 && !c->t->v[T_GENRE]) {
                uint16_t gi = at_be16(tagbuf);
                if (gi >= 1) {
                    const char *gname = at_id3v1_genre((uint32_t)(gi - 1));
                    if (gname) at_set_utf8(c->t, T_GENRE, (const uint8_t *)gname, (uint32_t)LS_STRLEN(gname));
                }
            }
            break;
        }
    }
}

static uint32_t mp4_duration(uint64_t ticks, uint32_t scale)
{
    if (!scale || ticks > (uint64_t)UINT32_MAX * scale / 1000) return 0;
    return (uint32_t)(ticks * 1000 / scale);
}

/* Each MPEG-4 descriptor has a tag and a variable-length, 7-bit size. */
static int mp4_descriptor(const uint8_t **data, unsigned *size, uint8_t tag)
{
    const uint8_t *p = *data;
    if (*size < 2 || p[0] != tag) return 0;
    unsigned len = 0;
    for (unsigned i = 1; i < *size && i <= 4; i++) {
        len = (len << 7) | (p[i] & 127);
        if (p[i] & 128) continue;
        if (len > *size - i - 1) return 0;
        *data = p + i + 1;
        *size = len;
        return 1;
    }
    return 0;
}

static void mp4_aac_config(struct mp4_ctx *c, const uint8_t *p, unsigned n)
{
    static const uint32_t rates[] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350
    };
    if (n && *p == 3) {
        if (!mp4_descriptor(&p, &n, 3) || n < 3) return;
        unsigned flags = p[2], offset = 3 + ((flags & 128) ? 2 : 0);
        if (flags & 64) {
            if (offset >= n) return;
            offset += 1 + p[offset];
        }
        if (flags & 32) offset += 2;
        if (offset > n) return;
        p += offset;
        n -= offset;
    }
    if (!mp4_descriptor(&p, &n, 4) || n < 13) return;
    if (*p != 0x40 && (*p < 0x66 || *p > 0x68)) return;
    p += 13;
    n -= 13;
    if (!mp4_descriptor(&p, &n, 5) || n < 2) return;
    unsigned index = ((p[0] & 7) << 1) | (p[1] >> 7);
    unsigned channels = (p[1] >> 3) & 15;
    if (!c->sr && index < sizeof rates / sizeof *rates) c->sr = rates[index];
    if (index != 15 && channels) c->channels = channels;
}

static void mp4_audio_boxes(struct mp4_ctx *c, long pos, long end, int nested)
{
    for (int i = 0; i < 64 && end - pos >= 8; i++) {
        uint8_t type[4], buf[256];
        uint64_t next, header;
        if (!mp4_read_hdr(c->fd, pos, end, &next, &header, type)) break;
        long body = pos + (long)header;
        pos = (long)next;
        if (!nested && !LS_MEMCMP(type, "wave", 4)) {
            mp4_audio_boxes(c, body, pos, 1);
            continue;
        }
        if (LS_MEMCMP(type, c->is_alac ? "alac" : "esds", 4)) continue;
        long n = pos - body;
        if (n < 4 || n > (long)sizeof buf || ls_seek(c->fd, body) != body ||
            ls_read(c->fd, buf, n) != n) continue;
        if (!c->is_alac) mp4_aac_config(c, buf + 4, n - 4);
        else if (n >= 28) {
            c->bits = buf[9];
            c->channels = buf[13];
            c->avg_bps = at_be32(buf + 20);
            uint32_t sr = at_be32(buf + 24);
            if (sr) c->sr = sr;
        }
    }
}

static void mp4_parse_stsd(struct mp4_ctx *c, long pos, long end)
{
    uint8_t buf[28];
    c->saw_stsd = 1;
    if (c->audio_entry || end - pos < 8 || ls_seek(c->fd, pos) != pos ||
        ls_read(c->fd, buf, 8) != 8) return;
    uint32_t count = at_be32(buf + 4);
    pos += 8;
    for (uint32_t i = 0; i < count && i < 64; i++) {
        uint8_t type[4];
        uint64_t next, header;
        if (!mp4_read_hdr(c->fd, pos, end, &next, &header, type)) return;
        long body = pos + (long)header;
        pos = (long)next;
        c->entry_type = at_be32(type);
        int alac = !LS_MEMCMP(type, "alac", 4);
        if (!alac && LS_MEMCMP(type, "mp4a", 4)) continue;
        if (pos - body < 28 || ls_seek(c->fd, body) != body ||
            ls_read(c->fd, buf, 28) != 28) continue;
        c->audio_entry = 1;
        c->is_alac = alac;
        c->channels = at_be16(buf + 16);
        c->sr = at_be16(buf + 24);
        /* QuickTime version 1 includes four extra packet fields. */
        long skip = at_be16(buf + 8) == 1 ? 44 : 28;
        if (pos - body >= skip) mp4_audio_boxes(c, body + skip, pos, 0);
        /* Classic advertises 16 bits untruncated, separately from ALAC input depth. */
        c->supported = c->channels >= 1 && c->channels <= 2 &&
                       (!alac || c->bits == 16 || c->bits == 24);
        return;
    }
}

static void mp4_time_table(struct mp4_ctx *c, long pos, long end)
{
    uint8_t h[8];
    if (end - pos < 8 || ls_seek(c->fd, pos) != pos || ls_read(c->fd, h, 8) != 8) return;
    uint32_t count = at_be32(h + 4);
    if (count > (uint32_t)(end - pos - 8) / 8 || count > 1048576) return;
    uint64_t ticks = 0;
    while (count) {
        uint32_t take = count < 1024 ? count : 1024;
        if (ls_read(c->fd, tagbuf, take * 8) != (long)take * 8) return;
        for (uint32_t i = 0; i < take; i++) {
            const uint8_t *e = tagbuf + i * 8;
            uint64_t add = (uint64_t)at_be32(e) * at_be32(e + 4);
            if (add > UINT64_MAX - ticks) return;
            ticks += add;
        }
        count -= take;
    }
    c->ticks = ticks;
}

static void mp4_walk(struct mp4_ctx *c, long pos, long end, int depth)
{
    int guard = 0;
    if (depth > 8) return;
    while (end - pos >= 8 && guard++ < 256) {
        uint64_t bend, hlen;
        uint8_t fcc[4];
        if (!mp4_read_hdr(c->fd, pos, end, &bend, &hlen, fcc)) break;
        long p = pos + (long)hlen, e = (long)bend;
        pos = e;

        if (!LS_MEMCMP(fcc, "moov", 4)) c->saw_moov = 1;
        if (!LS_MEMCMP(fcc, "trak", 4)) {
            if (c->audio_entry) continue;
            c->media_ms = c->media_scale = 0;
            c->ticks = 0;
            mp4_walk(c, p, e, depth + 1);
        } else if ((!LS_MEMCMP(fcc, "mvhd", 4) || !LS_MEMCMP(fcc, "mdhd", 4)) && e - p >= 20) {
            uint8_t b[32];
            long rn = e - p > (long)sizeof b ? (long)sizeof b : e - p;
            if (ls_seek(c->fd, p) != p || ls_read(c->fd, b, rn) != rn ||
                b[0] > 1 || (b[0] && rn < 32)) continue;
            uint32_t scale = at_be32(b + (b[0] ? 20 : 12));
            uint64_t dur = b[0] ? at_be64(b + 24) : at_be32(b + 16);
            if (!b[0] && dur == UINT32_MAX) dur = 0;
            if (fcc[1] == 'v') c->ms = mp4_duration(dur, scale);
            else {
                c->media_scale = scale;
                c->media_ms = mp4_duration(dur, scale);
            }
        } else if (!LS_MEMCMP(fcc, "stts", 4) && !c->ms && !c->media_ms) {
            mp4_time_table(c, p, e);
        } else if (!LS_MEMCMP(fcc, "stsd", 4)) {
            mp4_parse_stsd(c, p, e);
        } else if (!LS_MEMCMP(fcc, "ilst", 4)) {
            mp4_parse_ilst(c, p, e);
        } else if (!LS_MEMCMP(fcc, "meta", 4) && e - p >= 8) {
            uint8_t probe[8];
            if (ls_seek(c->fd, p) == p && ls_read(c->fd, probe, 8) == 8) {
                /* Standard ISO FullBox has 4-byte version/flags before first child atom. */
                long sub = (!LS_MEMCMP(probe + 4, "hdlr", 4) || !LS_MEMCMP(probe + 4, "ilst", 4))
                           ? p : (p + 4);
                mp4_walk(c, sub, e, depth + 1);
            }
        } else if (!LS_MEMCMP(fcc, "moov", 4) ||
                   !LS_MEMCMP(fcc, "mdia", 4) || !LS_MEMCMP(fcc, "minf", 4) ||
                   !LS_MEMCMP(fcc, "stbl", 4) || !LS_MEMCMP(fcc, "udta", 4)) {
            mp4_walk(c, p, e, depth + 1);
        }
    }
}

static int read_mp4_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    struct mp4_ctx c;
    LS_MEMSET(&c, 0, sizeof c);
    c.fd = open_media(path);
    if (c.fd < 0) return -1;
    c.fsz = ls_fsize(c.fd);
    c.t = t;
    if (c.fsz >= 16) mp4_walk(&c, 0, c.fsz, 0);
    ls_close(c.fd);
    if (!c.ms) c.ms = c.media_ms ? c.media_ms :
                      mp4_duration(c.ticks, c.media_scale ? c.media_scale : c.sr);
    if (!c.audio_entry) {
        const char *why = !c.saw_moov ? "missing moov" : !c.saw_stsd ? "missing stsd" :
                          "no supported audio entry";
        LS_SNPRINTF(skip_reason, sizeof skip_reason, "MP4 %s (size=%d entry=%08x)",
                    why, (int)c.fsz, (unsigned)c.entry_type);
        return -1;
    }
    if (!c.ms || !c.supported || c.sr < 8000 || c.sr > 48000) {
        const char *why = c.is_alac && !c.bits ? "missing or invalid cookie" :
                          c.is_alac && c.bits != 16 && c.bits != 24 ? "requires 16- or 24-bit" :
                          c.channels > 2 ? "requires mono or stereo" :
                          !c.supported ? "missing or unsupported audio format" :
                          !c.ms ? "missing duration" : "rate outside 8000-48000 Hz";
        LS_SNPRINTF(skip_reason, sizeof skip_reason, "%s %s (bits=%u channels=%u rate=%u)",
                    c.is_alac ? "ALAC" : "MP4", why, c.bits, c.channels, (unsigned)c.sr);
        return -1;
    }
    ai->sr = c.sr ? c.sr : 44100u;
    ai->ms = c.ms;
    ai->ns = (uint64_t)ai->ms * (uint64_t)ai->sr / 1000ULL;
    ai->kbps = c.avg_bps ? (c.avg_bps / 1000u) : 0u;
    ai->is_audiobook = (uint8_t)(has_ext(path, ".m4b") ? 1 : 0);
    ai->filetype = ai->is_audiobook ? FT_M4B : FT_M4A;
    ai->kind = c.is_alac ? "Apple Lossless audio file" : "AAC audio file";
    ai->vbr = 0;
    ai->mpeg_type = 0;
    ai->is_flac = 0;
    return 0;
}

/* ---------------- MP3 (ID3v2 + ID3v1 + MPEG Layer III) ---------------- */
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
    static const uint16_t br_v1[16] = {
        0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0
    };
    static const uint16_t br_v2[16] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0
    };
    static const uint16_t sr_tab[4][3] = {
        { 11025, 12000,  8000 }, /* MPEG 2.5 */
        {     0,     0,     0 },
        { 22050, 24000, 16000 }, /* MPEG 2 */
        { 44100, 48000, 32000 }, /* MPEG 1 */
    };
    struct mpeg_hdr r;
    LS_MEMSET(&r, 0, sizeof r);
    if (b[0] != 0xffu || (b[1] & 0xe0u) != 0xe0u) return r;
    uint32_t ver = (b[1] >> 3) & 3u;
    uint32_t lay = (b[1] >> 1) & 3u;
    uint32_t bri = (b[2] >> 4) & 15u;
    uint32_t sri = (b[2] >> 2) & 3u;
    uint32_t pad = (b[2] >> 1) & 1u;
    uint32_t chm = (b[3] >> 6) & 3u;
    if (ver == 1 || lay != 1 || bri == 0 || bri == 15 || sri == 3) return r;
    r.sr = sr_tab[ver][sri];
    r.kbps = (ver == 3) ? br_v1[bri] : br_v2[bri];
    r.spf = (ver == 3) ? 1152u : 576u;
    r.frame_len = ((ver == 3 ? 144000u : 72000u) * r.kbps) / r.sr + pad;
    r.side_info = (ver == 3) ? (chm == 3 ? 17u : 32u) : (chm == 3 ? 9u : 17u);
    r.valid = (r.frame_len >= 24u && r.sr > 0u) ? 1 : 0;
    return r;
}

static int read_mp3_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h10[10];
    int fd = open_media(path);
    long fsz, audio_start = 0, audio_end;
    if (fd < 0) return -1;
    fsz = ls_fsize(fd);
    if (fsz < 128 || ls_read(fd, h10, 10) != 10) {
        LS_SNPRINTF(skip_reason, sizeof skip_reason, "MP3 %s (size=%d)",
                    fsz >= 0 && fsz < 128 ? "too short" : "header read failed", (int)fsz);
        ls_close(fd);
        return -1;
    }
    audio_end = fsz;

    /* 1. Leading ID3v2 tag */
    if (!LS_MEMCMP(h10, "ID3", 3) &&
        h10[3] >= 2 && h10[3] <= 4) {
        uint32_t tsz = at_syncsafe(h10 + 6);
        uint32_t footer = h10[3] == 4 && (h10[5] & 0x10u) ? 10u : 0u;
        audio_start = 10L + (long)tsz + (long)footer;
        if (audio_start >= fsz) audio_start = 0;
        if (tsz <= (uint32_t)fsz - 10)
            read_mp3_tags(fd, tsz, h10[3], h10[5], t);
    }

    /* 2. Trailing ID3v1 fallback */
    if (fsz >= 128 && ls_seek(fd, fsz - 128) == fsz - 128) {
        uint8_t v1[128];
        if (ls_read(fd, v1, 128) == 128 && !LS_MEMCMP(v1, "TAG", 3)) {
            audio_end = fsz - 128;
            at_set_latin1(t, T_TITLE, v1 + 3, 30);
            at_set_latin1(t, T_ARTIST, v1 + 33, 30);
            at_set_latin1(t, T_ALBUM, v1 + 63, 30);
            at_set_latin1(t, T_DATE, v1 + 93, 4);
            if (v1[125] == 0 && v1[126] != 0)
                at_set_num_pair(t, T_TRACKNUMBER, v1[126], 0);
            if (!t->v[T_GENRE]) {
                const char *gn = at_id3v1_genre(v1[127]);
                if (gn) at_set_utf8(t, T_GENRE, (const uint8_t *)gn, (uint32_t)LS_STRLEN(gn));
            }
        }
    }

    /* Look up to 1 MiB past the tag. Overlap windows by more than the
     * longest Layer III frame so the next header can confirm a candidate. */
    struct mpeg_hdr mh = {0};
    long foff = -1;
    uint32_t xing_frames = 0;
    uint8_t is_vbr = 0;
    long limit = audio_end - audio_start;
    if (limit < 0) limit = 0;
    if (limit > 1048576L) limit = 1048576L;
    for (long off = 0; off < limit && !mh.valid; off += 32768) {
        long pos = audio_start + off, want = audio_end - pos;
        if (want > 32768 + 2048) want = 32768 + 2048;
        if (ls_seek(fd, pos) != pos || ls_read(fd, tagbuf, want) != want) {
            LS_SNPRINTF(skip_reason, sizeof skip_reason, "MP3 read failed at %u", (unsigned)pos);
            ls_close(fd);
            return -1;
        }
        for (long i = 0; i < 32768 && off + i < limit && i + 4 <= want; i++) {
            if (tagbuf[i] != 0xff) continue;
            struct mpeg_hdr cand = parse_mpeg_hdr(tagbuf + i);
            if (!cand.valid || i + (long)cand.frame_len > want) continue;
            long xoff = i + 4 + (long)cand.side_info;
            if (xoff + 12 <= want &&
                (!LS_MEMCMP(tagbuf + xoff, "Xing", 4) || !LS_MEMCMP(tagbuf + xoff, "Info", 4))) {
                if (at_be32(tagbuf + xoff + 4) & 1u) xing_frames = at_be32(tagbuf + xoff + 8);
                is_vbr = (uint8_t)(tagbuf[xoff] == 'X');
            } else if (i + 54 <= want && !LS_MEMCMP(tagbuf + i + 36, "VBRI", 4)) {
                xing_frames = at_be32(tagbuf + i + 50);
                is_vbr = 1;
            } else if (i + (long)cand.frame_len + 4 <= want) {
                struct mpeg_hdr next = parse_mpeg_hdr(tagbuf + i + cand.frame_len);
                if (!next.valid || next.sr != cand.sr) continue;
            }
            mh = cand;
            foff = pos + i;
            break;
        }
    }
    ls_close(fd);
    if (!mh.valid) {
        LS_SNPRINTF(skip_reason, sizeof skip_reason,
                    "MP3 no Layer III frames (size=%u start=%u scanned=%u header=%08x)",
                    (unsigned)fsz, (unsigned)audio_start, (unsigned)limit, (unsigned)at_be32(h10));
        return -1;
    }

    uint64_t abytes = (audio_end > foff) ? (uint64_t)(audio_end - foff) : 0ULL;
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
    if (!ai->ms) ai->ms = 1000u;
    ai->filetype = FT_MP3;
    ai->kind = "MPEG audio file";
    ai->vbr = is_vbr;
    ai->mpeg_type = 1;
    ai->is_flac = 0;
    ai->is_audiobook = 0;
    return 0;
}

/* ---------------- WAV (RIFF WAVE) ---------------- */
static int probe_audio(const char *path, uint32_t *sr, uint64_t *frames)
{
    int rc = OP->probe ? OP->probe(path, sr, frames) : -1;
    no_decoder = rc < 0;
    if (rc > 0) return 1;
    if (!rc) {
        int fd = open_media(path);
        if (fd < 0) return 0;
        ls_close(fd);
    }
    LS_SNPRINTF(skip_reason, sizeof skip_reason, "%s",
                rc < 0 ? "no enabled decoder" : "decoder probe failed");
    return 0;
}

static int read_wav_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h12[12], ch[8];
    int fd = open_media(path);
    long fsz, pos = 12;
    int native_pcm = 0;
    uint32_t sr = 0, blk = 0, bps = 0, byte_rate = 0, data_sz = 0;
    if (fd < 0) return -1;
    fsz = ls_fsize(fd);
    if (fsz < 44 || ls_read(fd, h12, 12) != 12 ||
        LS_MEMCMP(h12, "RIFF", 4) || LS_MEMCMP(h12 + 8, "WAVE", 4)) {
        ls_close(fd);
        return -1;
    }
    while (pos + 8 <= fsz) {
        if (ls_seek(fd, pos) != pos || ls_read(fd, ch, 8) != 8) break;
        uint32_t csz = g32(ch + 4);
        long cpos = pos + 8;
        if (!LS_MEMCMP(ch, "fmt ", 4) && csz >= 16) {
            uint8_t fmt[16];
            if (ls_read(fd, fmt, 16) == 16) {
                sr = g32(fmt + 4);
                byte_rate = g32(fmt + 8);
                blk = g16(fmt + 12);
                bps = g16(fmt + 14);
                uint32_t channels = g16(fmt + 2);
                native_pcm = g16(fmt) == 1 && channels && channels <= 2 &&
                             (bps == 8 || bps == 16) && blk == channels * bps / 8 &&
                             sr >= 8000 && sr <= 48000;
            }
        } else if (!LS_MEMCMP(ch, "data", 4)) {
            data_sz = csz;
        } else if (!LS_MEMCMP(ch, "LIST", 4) && csz >= 4 && csz <= AT_RAW_CAP) {
            if (ls_read(fd, tagbuf, (long)csz) == (long)csz && !LS_MEMCMP(tagbuf, "INFO", 4)) {
                uint32_t q = 4;
                while (q + 8 <= csz) {
                    uint32_t il = g32(tagbuf + q + 4);
                    if (q + 8 + il > csz) break;
                    int tidx = -1;
                    if (!LS_MEMCMP(tagbuf + q, "INAM", 4)) tidx = T_TITLE;
                    else if (!LS_MEMCMP(tagbuf + q, "IART", 4)) tidx = T_ARTIST;
                    else if (!LS_MEMCMP(tagbuf + q, "IPRD", 4)) tidx = T_ALBUM;
                    else if (!LS_MEMCMP(tagbuf + q, "IGNR", 4)) tidx = T_GENRE;
                    else if (!LS_MEMCMP(tagbuf + q, "ICRD", 4)) tidx = T_DATE;
                    else if (!LS_MEMCMP(tagbuf + q, "ITRK", 4)) tidx = T_TRACKNUMBER;
                    if (tidx >= 0) at_set_latin1(t, tidx, tagbuf + q + 8, il);
                    q += 8 + ((il + 1u) & ~1u);
                }
            }
        } else if ((!LS_MEMCMP(ch, "id3 ", 4) || !LS_MEMCMP(ch, "ID3 ", 4)) &&
                   csz >= 10 && csz <= AT_RAW_CAP) {
            if (ls_read(fd, tagbuf, (long)csz) == (long)csz && !LS_MEMCMP(tagbuf, "ID3", 3) &&
                tagbuf[3] >= 2 && tagbuf[3] <= 4) {
                uint32_t tsz = at_syncsafe(tagbuf + 6);
                if (tsz > csz - 10) tsz = csz - 10;
                at_parse_id3v2_buf(tagbuf + 10, tsz, tagbuf[3], tagbuf[5], t);
            }
        }
        if (csz > (uint32_t)(fsz - cpos)) { ls_close(fd); return -1; }
        pos = cpos + (long)((csz + 1u) & ~1u);
    }
    ls_close(fd);
    if (!sr || !data_sz || !blk || data_sz > (uint32_t)fsz) return -1;
    if (!native_pcm && !probe_audio(path, &sr, &ai->ns)) return -1;
    ai->sr = sr;
    ai->ns = blk ? (uint64_t)data_sz / blk : (uint64_t)data_sz * 8ULL / (bps ? bps : 16u);
    ai->ms = (uint32_t)(ai->ns * 1000ULL / sr);
    ai->kbps = byte_rate ? (byte_rate * 8u / 1000u) : 0u;
    ai->filetype = FT_WAV;
    ai->kind = "WAV audio file";
    ai->vbr = 0;
    ai->mpeg_type = 0;
    ai->is_flac = 0;
    ai->is_audiobook = 0;
    return 0;
}

/* ---------------- AIFF / AIFC ---------------- */
static uint32_t aiff_ext80_to_u32(const uint8_t b[10])
{
    int exp = (int)(((uint32_t)(b[0] & 0x7fu) << 8) | b[1]) - 16383;
    uint32_t hi = at_be32(b + 2);
    if (exp < 0 || exp > 31) return 0;
    return hi >> (31 - exp);
}

static int read_aiff_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h12[12], ch[8];
    int fd = open_media(path);
    long fsz, pos = 12;
    int native_pcm = 0;
    uint32_t sr = 0, frames = 0;
    if (fd < 0) return -1;
    fsz = ls_fsize(fd);
    if (fsz < 38 || ls_read(fd, h12, 12) != 12 || LS_MEMCMP(h12, "FORM", 4) ||
        (LS_MEMCMP(h12 + 8, "AIFF", 4) && LS_MEMCMP(h12 + 8, "AIFC", 4))) {
        ls_close(fd);
        return -1;
    }
    while (pos + 8 <= fsz) {
        if (ls_seek(fd, pos) != pos || ls_read(fd, ch, 8) != 8) break;
        uint32_t csz = at_be32(ch + 4);
        long cpos = pos + 8;
        if (!LS_MEMCMP(ch, "COMM", 4) && csz >= 18) {
            uint8_t comm[18];
            if (ls_read(fd, comm, 18) == 18) {
                frames = at_be32(comm + 2);
                sr = aiff_ext80_to_u32(comm + 8);
                native_pcm = !LS_MEMCMP(h12 + 8, "AIFF", 4) &&
                             at_be16(comm) >= 1 && at_be16(comm) <= 2 &&
                             at_be16(comm + 6) == 16 && sr >= 8000 && sr <= 48000;
            }
        } else if (!LS_MEMCMP(ch, "NAME", 4) && csz > 0 && csz <= 512) {
            if (ls_read(fd, tagbuf, (long)csz) == (long)csz)
                at_set_latin1(t, T_TITLE, tagbuf, csz);
        } else if (!LS_MEMCMP(ch, "AUTH", 4) && csz > 0 && csz <= 512) {
            if (ls_read(fd, tagbuf, (long)csz) == (long)csz)
                at_set_latin1(t, T_ARTIST, tagbuf, csz);
        } else if ((!LS_MEMCMP(ch, "ID3 ", 4) || !LS_MEMCMP(ch, "id3 ", 4)) &&
                   csz >= 10 && csz <= AT_RAW_CAP) {
            if (ls_read(fd, tagbuf, (long)csz) == (long)csz && !LS_MEMCMP(tagbuf, "ID3", 3) &&
                tagbuf[3] >= 2 && tagbuf[3] <= 4) {
                uint32_t tsz = at_syncsafe(tagbuf + 6);
                if (tsz > csz - 10) tsz = csz - 10;
                at_parse_id3v2_buf(tagbuf + 10, tsz, tagbuf[3], tagbuf[5], t);
            }
        }
        if (csz > (uint32_t)(fsz - cpos)) { ls_close(fd); return -1; }
        pos = cpos + (long)((csz + 1u) & ~1u);
    }
    ls_close(fd);
    if (!sr || !frames) return -1;
    if (!native_pcm && !probe_audio(path, &sr, &ai->ns)) return -1;
    ai->sr = sr;
    ai->ns = frames;
    ai->ms = (uint32_t)((uint64_t)frames * 1000ULL / sr);
    ai->kbps = 0;
    ai->filetype = FT_AIFF;
    ai->kind = "AIFF audio file";
    ai->vbr = 0;
    ai->mpeg_type = 0;
    ai->is_flac = 0;
    ai->is_audiobook = 0;
    return 0;
}

/* The active framer checks the complete stream header and supplies duration.
 * Only metadata from the first logical Ogg stream or the APEv2 footer is used. */
static void read_comments(struct tags *tags, const uint8_t *p, uint32_t n,
                          uint32_t count, int ape)
{
    while (count-- && n >= 4) {
        uint32_t bytes = g32(p);
        p += 4;
        n -= 4;
        uint32_t key = 0;
        if (ape) {
            if (n < 4) break;
            uint32_t flags = g32(p);
            p += 4;
            n -= 4;
            while (key < n && p[key]) key++;
            if (key == n || bytes > n - key - 1) break;
            if (!(flags & 6))
                for (int i = 0; i < NTAGS; i++)
                    if (key_is(p, key, tag_names[i])) at_set_utf8(tags, i, p + key + 1, bytes);
            bytes += key + 1;
        } else {
            if (bytes > n) break;
            while (key < bytes && p[key] != '=') key++;
            if (key < bytes)
                for (int i = 0; i < NTAGS; i++)
                    if (key_is(p, key, tag_names[i]))
                        at_set_utf8(tags, i, p + key + 1, bytes - key - 1);
        }
        p += bytes;
        n -= bytes;
    }
}

static int read_extension_audio(const char *path, struct audio_info *ai, struct tags *tags)
{
    if (!probe_audio(path, &ai->sr, &ai->ns) || !ai->sr || !ai->ns) return -1;
    int fd = open_media(path);
    if (fd < 0) return -1;
    ai->vbr = 1;
    ai->mpeg_type = 1;
    if (has_ext(path, ".wv")) {
        ai->filetype = 0x57562020;
        ai->kind = "WavPack audio file";
        long end = ls_fsize(fd);
        uint8_t footer[32];
        if (end >= 32 && ls_seek(fd, end - 32) == end - 32 && ls_read(fd, footer, 32) == 32 &&
            !LS_MEMCMP(footer, "APETAGEX", 8)) {
            uint32_t size = g32(footer + 12);
            if (size >= 32 && size <= AT_RAW_CAP && size <= (uint32_t)end &&
                ls_seek(fd, end - (long)size) == end - (long)size && ls_read(fd, tagbuf, size) == (long)size)
                read_comments(tags, tagbuf, size - 32, g32(footer + 16), 1);
        }
    } else {
        long got = ls_read(fd, tagbuf, 32768);
        if (got < 0) { ls_close(fd); return -1; }
        uint32_t offset = 0;
        for (int page = 0; page < 2; page++) {
            if (offset + 27 > (uint32_t)got || LS_MEMCMP(tagbuf + offset, "OggS", 4)) break;
            uint32_t segments = tagbuf[offset + 26];
            uint32_t start = offset + 27 + segments;
            if (start + 8 > (uint32_t)got) break;
            uint32_t bytes = 0;
            for (uint32_t i = 0; i < segments; i++) bytes += tagbuf[offset + 27 + i];
            const uint8_t *data = tagbuf + start;
            if (!page) {
                int opus = !LS_MEMCMP(data, "OpusHead", 8);
                if (!opus && LS_MEMCMP(data, "\1vorbis", 7)) break;
                ai->kind = opus ? "Opus audio file" : "Vorbis audio file";
                ai->filetype = opus ? 0x4f505553 : 0x4f474720;
            } else {
                int opus = ai->filetype == 0x4f505553;
                uint32_t prefix = opus ? 8 : 7;
                if (LS_MEMCMP(data, opus ? "OpusTags" : "\3vorbis", prefix)) break;
                uint32_t avail = (uint32_t)got - start;
                if (avail > bytes) avail = bytes;
                if (avail < prefix + 8) break;
                uint32_t vendor = g32(data + prefix);
                if (vendor > avail - prefix - 8) break;
                uint32_t header = prefix + 8 + vendor;
                read_comments(tags, data + header, avail - header, g32(data + header - 4), 0);
            }
            offset = start + bytes;
        }
    }
    ls_close(fd);
    return ai->kind ? 0 : -1;
}

/* Unified dispatcher for all audio formats under /Music/. */
static int read_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    LS_MEMSET(ai, 0, sizeof *ai);
    LS_MEMSET(t, 0, sizeof *t);
    at_pool_reset();
    if (has_ext(path, ".flac")) {
        if (!probe_audio(path, &ai->sr, &ai->ns)) return -1;
        if (read_flac(path, &ai->sr, &ai->ns, t) < 0) return -1;
        ai->ms = (uint32_t)(ai->ns * 1000ULL / ai->sr);
        ai->filetype = FT_FLAC;
        ai->kind = "FLAC audio file";
        ai->vbr = 1;
        ai->mpeg_type = 1;
        ai->is_flac = 1;
        return 0;
    }
    if (has_ext(path, ".wv") || has_ext(path, ".opus") ||
        has_ext(path, ".oga") || has_ext(path, ".ogg"))
        return read_extension_audio(path, ai, t);
    if (has_ext(path, ".m4a") || has_ext(path, ".m4b") || has_ext(path, ".mp4"))
        return read_mp4_audio(path, ai, t);
    if (has_ext(path, ".mp3"))
        return read_mp3_audio(path, ai, t);
    if (has_ext(path, ".wav"))
        return read_wav_audio(path, ai, t);
    if (has_ext(path, ".aiff") || has_ext(path, ".aif") || has_ext(path, ".aifc") || has_ext(path, ".afc"))
        return read_aiff_audio(path, ai, t);
    return -1;
}

#endif
