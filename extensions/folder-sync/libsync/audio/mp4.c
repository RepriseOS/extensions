/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

struct mp4_ctx {
    int fd;
    long fsz;
    uint32_t sr;
    uint32_t ms; /* Duration in ms */
    uint32_t avg_bps;
    int is_alac;
    int is_usac;
    int supported;
    int audio_entry;
    int saw_moov;
    int saw_stsd;
    uint32_t entry_type;
    uint32_t media_scale;
    uint32_t media_ms;
    uint64_t ticks;
    uint64_t media_ticks;
    uint64_t edit_start; /* Media time of the only edit, in ticks */
    int edits;
    uint32_t aac_rate; /* Rate of the AAC core, half the output rate for HE-AAC */
    uint32_t start_padding;
    uint32_t end_padding;
    uint64_t samples; /* Between the paddings, 0 without an iTunSMPB tag */
    unsigned bits;
    unsigned channels;
    struct tags *t;
};

static int mp4_read_hdr(int fd, long pos, long end, uint64_t *box_end, uint64_t *hdr_len, uint8_t fourcc[4])
{
    uint8_t h[8];
    uint32_t s32;

    if (pos >= end || end - pos < 8) {
        return 0;
    }
    if (ls_seek(fd, pos) != pos || ls_read(fd, h, 8) != 8) {
        return 0;
    }

    s32 = at_be32(h);
    memcpy(fourcc, h + 4, 4);
    if (s32 == 1) {
        uint8_t ext[8];
        uint64_t s64;

        if (end - pos < 16 || ls_read(fd, ext, 8) != 8) {
            return 0;
        }

        s64 = at_be64(ext);
        if (s64 < 16 || s64 > (uint64_t)(end - pos)) {
            return 0;
        }

        *hdr_len = 16;
        *box_end = (uint64_t)pos + s64;
        return 1;
    }
    if (s32 == 0) {
        *hdr_len = 8;
        *box_end = (uint64_t)end;
        return 1;
    }
    if (s32 < 8 || (uint64_t)s32 > (uint64_t)(end - pos)) {
        return 0;
    }

    *hdr_len = 8;
    *box_end = (uint64_t)pos + s32;
    return 1;
}

enum mp4_value {
    MP4_TEXT,
    MP4_TRACK,
    MP4_DISC, /* Disc number */
    MP4_GENRE,
    MP4_COVER,
};

static void mp4_set_value(struct tags *t, int field, enum mp4_value kind, uint32_t length)
{
    const uint8_t *data = ls_state.tagbuf;

    if (kind == MP4_TEXT) {
        at_set_utf8(t, field, data, length);
    } else if (kind == MP4_TRACK && length >= 6) {
        at_set_num_pair(t, T_TRACKNUMBER, at_be16(data + 2), at_be16(data + 4));
    } else if (kind == MP4_DISC && length >= 4) {
        at_set_num_pair(t, T_DISCNUMBER, at_be16(data + 2), 0);
    } else if (kind == MP4_GENRE && length >= 2 && t->v[T_GENRE] == NULL) {
        uint16_t code = at_be16(data);
        const char *genre = code ? at_id3v1_genre(code - 1u) : NULL;

        if (genre != NULL) {
            at_set_utf8(t, T_GENRE, (const uint8_t *)genre, (uint32_t)strlen(genre));
        }
    }
}

static void mp4_read_value(struct mp4_ctx *c, long ipos, long iend, int field, enum mp4_value kind)
{
    while (ipos + 16 <= iend) {
        uint64_t dbend, dhlen;
        uint8_t dfcc[4];
        long dpos, dend;
        long plen;
        uint8_t temp[8];

        if (!mp4_read_hdr(c->fd, ipos, iend, &dbend, &dhlen, dfcc)) {
            break;
        }

        dpos = ipos + (long)dhlen;
        dend = (long)dbend;
        ipos = dend;
        if (memcmp(dfcc, "data", 4) || dend - dpos < 8) {
            continue;
        }

        plen = dend - (dpos + 8);
        if (kind == MP4_COVER) {
            if (plen > 0) {
                ls_state.picture_offset = dpos + 8;
                ls_state.picture_size = plen;
            }
            break;
        }
        if (plen <= 0 || plen > 4096) {
            continue;
        }

        if (ls_seek(c->fd, dpos) != dpos || ls_read(c->fd, temp, 8) != 8) {
            break;
        }
        if ((uint32_t)plen > AT_RAW_CAP) {
            plen = (long)AT_RAW_CAP;
        }
        if (ls_read(c->fd, ls_state.tagbuf, plen) != plen) {
            break;
        }

        mp4_set_value(c->t, field, kind, (uint32_t)plen);
        return;
    }
}

static int parse_hex(const uint8_t **text, const uint8_t *end, uint64_t *value)
{
    const uint8_t *p = *text;
    int digits = 0;

    while (p < end && *p == ' ') {
        ++p;
    }

    *value = 0;
    for (; p < end && digits < 16; ++p, ++digits) {
        unsigned c = *p;

        if (c >= '0' && c <= '9') {
            c -= '0';
        } else if ((c | 32) >= 'a' && (c | 32) <= 'f') {
            c = (c | 32) - 'a' + 10;
        } else {
            break;
        }
        *value = *value << 4 | c;
    }

    *text = p;
    return digits > 0;
}

/* iTunSMPB holds a zero, the start padding, the end padding and the sample count, in hexadecimal. */
static void mp4_parse_gapless(struct mp4_ctx *c, long pos, long end)
{
    static const char name[] = "iTunSMPB";
    int named = 0;

    for (int i = 0; i < 8 && end - pos >= 8; ++i) {
        uint8_t type[4], buf[8 + 64];
        uint64_t next, header, values[4];
        const uint8_t *text = buf + 8;
        long body, n;

        if (!mp4_read_hdr(c->fd, pos, end, &next, &header, type)) {
            return;
        }

        body = pos + (long)header;
        pos = (long)next;
        n = pos - body;
        if (n > (long)sizeof(buf)) {
            n = sizeof(buf);
        }
        if (memcmp(type, "name", 4) && (!named || memcmp(type, "data", 4))) {
            continue;
        }
        if (ls_seek(c->fd, body) != body || ls_read(c->fd, buf, n) != n) {
            return;
        }
        if (!named) {
            if (n != 4 + (long)sizeof(name) - 1 || memcmp(buf + 4, name, sizeof(name) - 1)) {
                return;
            }
            named = 1;
            continue;
        }

        for (int j = 0; j < 4; ++j) {
            if (n < 8 || !parse_hex(&text, buf + n, &values[j])) {
                return;
            }
        }
        if (!values[0] && values[1] <= UINT16_MAX && values[2] <= UINT16_MAX && values[3] <= UINT32_MAX) {
            c->start_padding = (uint32_t)values[1];
            c->end_padding = (uint32_t)values[2];
            c->samples = values[3];
        }
        return;
    }
}

static void mp4_parse_ilst(struct mp4_ctx *c, long pos, long end)
{
    int guard = 0;

    while (end - pos >= 8 && guard++ < 256) {
        uint64_t bend, hlen;
        uint8_t fcc[4];
        long ipos, iend;
        int tidx;
        enum mp4_value kind = MP4_TEXT;

        if (!mp4_read_hdr(c->fd, pos, end, &bend, &hlen, fcc)) {
            break;
        }

        ipos = pos + (long)hlen;
        iend = (long)bend;
        pos = iend;

        /* Three octal digits keep the copyright byte (0xa9) separate from the tag name. */
        tidx = -1;
        if (!memcmp(fcc, "\251nam", 4)) {
            tidx = T_TITLE;
        } else if (!memcmp(fcc, "\251ART", 4)) {
            tidx = T_ARTIST;
        } else if (!memcmp(fcc, "\251alb", 4)) {
            tidx = T_ALBUM;
        } else if (!memcmp(fcc, "aART", 4)) {
            tidx = T_ALBUMARTIST;
        } else if (!memcmp(fcc, "\251gen", 4)) {
            tidx = T_GENRE;
        } else if (!memcmp(fcc, "gnre", 4)) {
            tidx = T_GENRE;
            kind = MP4_GENRE;
        } else if (!memcmp(fcc, "\251wrt", 4)) {
            tidx = T_COMPOSER;
        } else if (!memcmp(fcc, "\251day", 4)) {
            tidx = T_DATE;
        } else if (!memcmp(fcc, "trkn", 4)) {
            tidx = T_TRACKNUMBER;
            kind = MP4_TRACK;
        } else if (!memcmp(fcc, "disk", 4)) {
            tidx = T_DISCNUMBER;
            kind = MP4_DISC;
        } else if (!memcmp(fcc, "covr", 4)) {
            kind = MP4_COVER;
        } else {
            if (!memcmp(fcc, "----", 4) && !c->samples) {
                mp4_parse_gapless(c, ipos, iend);
            }
            continue;
        }

        mp4_read_value(c, ipos, iend, tidx, kind);
    }
}

static uint32_t mp4_duration(uint64_t ticks, uint32_t scale)
{
    if (!scale || ticks > (uint64_t)UINT32_MAX * scale / 1000) {
        return 0;
    }
    return (uint32_t)(ticks * 1000 / scale);
}

/* Each MPEG-4 descriptor has a tag and a variable-length, 7-bit size. */
static int mp4_descriptor(const uint8_t **data, unsigned *size, uint8_t tag)
{
    const uint8_t *p = *data;
    unsigned len;

    if (*size < 2 || p[0] != tag) {
        return 0;
    }

    len = 0;

    for (unsigned i = 1; i < *size && i <= 4; ++i) {
        len = (len << 7) | (p[i] & 127);
        if (p[i] & 128) {
            continue;
        }
        if (len > *size - i - 1) {
            return 0;
        }

        *data = p + i + 1;
        *size = len;
        return 1;
    }
    return 0;
}

static void mp4_aac_config(struct mp4_ctx *c, const uint8_t *p, unsigned n)
{
    static const uint32_t rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                     22050, 16000, 12000, 11025, 8000,  7350};
    unsigned index;
    unsigned channels;

    if (n && *p == 3) {
        unsigned flags, offset;

        if (!mp4_descriptor(&p, &n, 3) || n < 3) {
            return;
        }
        flags = p[2];
        offset = 3 + ((flags & 128) ? 2 : 0);
        if (flags & 64) {
            if (offset >= n) {
                return;
            }
            offset += 1 + p[offset];
        }
        if (flags & 32) {
            offset += 2;
        }
        if (offset > n) {
            return;
        }
        p += offset;
        n -= offset;
    }
    if (!mp4_descriptor(&p, &n, 4) || n < 13) {
        return;
    }
    if (*p != 0x40 && (*p < 0x66 || *p > 0x68)) {
        return;
    }

    p += 13;
    n -= 13;
    if (!mp4_descriptor(&p, &n, 5) || n < 2) {
        return;
    }

    /* Escaped Audio Object Types use six extra bits before the rate. */
    if ((p[0] >> 3) == 31) {
        unsigned object = 32 + ((p[0] & 7) << 3) + (p[1] >> 5);
        c->is_usac = object == 42;
        return;
    }
    index = ((p[0] & 7) << 1) | (p[1] >> 7);
    channels = (p[1] >> 3) & 15;
    if (!c->sr && index < sizeof(rates) / sizeof(*rates)) {
        c->sr = rates[index];
    }
    if (index < sizeof(rates) / sizeof(*rates)) {
        c->aac_rate = rates[index];
    }
    if (index != 15 && channels) {
        c->channels = channels;
    }
}

static void mp4_audio_boxes(struct mp4_ctx *c, long pos, long end, int nested)
{
    for (int i = 0; i < 64 && end - pos >= 8; ++i) {
        uint8_t type[4], buf[256];
        uint64_t next, header;
        long body;
        long n;

        if (!mp4_read_hdr(c->fd, pos, end, &next, &header, type)) {
            break;
        }

        body = pos + (long)header;
        pos = (long)next;
        if (!nested && !memcmp(type, "wave", 4)) {
            mp4_audio_boxes(c, body, pos, 1);
            continue;
        }
        if (memcmp(type, c->is_alac ? "alac" : "esds", 4)) {
            continue;
        }

        n = pos - body;
        if (n < 4 || n > (long)sizeof(buf) || ls_seek(c->fd, body) != body || ls_read(c->fd, buf, n) != n) {
            continue;
        }
        if (!c->is_alac) {
            mp4_aac_config(c, buf + 4, n - 4);
        } else if (n >= 28) {
            uint32_t sr;

            c->bits = buf[9];
            c->channels = buf[13];
            c->avg_bps = at_be32(buf + 20);
            sr = at_be32(buf + 24);
            if (sr) {
                c->sr = sr;
            }
        }
    }
}

static void mp4_parse_stsd(struct mp4_ctx *c, long pos, long end)
{
    uint8_t buf[28];
    uint32_t count;

    c->saw_stsd = 1;
    if (c->audio_entry || end - pos < 8 || ls_seek(c->fd, pos) != pos || ls_read(c->fd, buf, 8) != 8) {
        return;
    }

    count = at_be32(buf + 4);
    pos += 8;

    for (uint32_t i = 0; i < count && i < 64; ++i) {
        uint8_t type[4];
        uint64_t next, header;
        long body;
        int alac;
        long skip;

        if (!mp4_read_hdr(c->fd, pos, end, &next, &header, type)) {
            return;
        }
        body = pos + (long)header;
        pos = (long)next;
        c->entry_type = at_be32(type);
        alac = !memcmp(type, "alac", 4);
        if (!alac && memcmp(type, "mp4a", 4)) {
            continue;
        }
        if (pos - body < 28 || ls_seek(c->fd, body) != body || ls_read(c->fd, buf, 28) != 28) {
            continue;
        }

        c->audio_entry = 1;
        c->is_alac = alac;
        c->channels = at_be16(buf + 16);
        c->sr = at_be16(buf + 24);
        /* QuickTime version 1 includes four extra packet fields. */
        skip = at_be16(buf + 8) == 1 ? 44 : 28;
        if (pos - body >= skip) {
            mp4_audio_boxes(c, body + skip, pos, 0);
        }

        /* Classic advertises 16 bits untruncated, separately from ALAC input depth. */
        c->supported = c->channels >= 1 && c->channels <= 2 && (!alac || c->bits == 16 || c->bits == 24);
        return;
    }
}

static void mp4_time_table(struct mp4_ctx *c, long pos, long end)
{
    uint8_t h[8];
    uint32_t count;
    uint64_t ticks;

    if (end - pos < 8 || ls_seek(c->fd, pos) != pos || ls_read(c->fd, h, 8) != 8) {
        return;
    }

    count = at_be32(h + 4);
    if (count > (uint32_t)(end - pos - 8) / 8 || count > 1048576) {
        return;
    }

    ticks = 0;

    while (count) {
        uint32_t take = count < 1024 ? count : 1024;

        if (ls_read(c->fd, ls_state.tagbuf, take * 8) != (long)take * 8) {
            return;
        }

        for (uint32_t i = 0; i < take; ++i) {
            const uint8_t *e = ls_state.tagbuf + i * 8;
            uint64_t add = (uint64_t)at_be32(e) * at_be32(e + 4);
            if (add > UINT64_MAX - ticks) {
                return;
            }
            ticks += add;
        }
        count -= take;
    }

    c->ticks = ticks;
}

static void mp4_edit_list(struct mp4_ctx *c, long pos, long end)
{
    uint8_t b[8 + 20];
    long n = end - pos < (long)sizeof(b) ? end - pos : (long)sizeof(b);
    uint32_t count;

    if (n < 8 || ls_seek(c->fd, pos) != pos || ls_read(c->fd, b, n) != n) {
        return;
    }

    count = at_be32(b + 4);
    c->edits = count < 2 ? (int)count : 2;
    if (count == 1 && n >= (b[0] ? 28 : 20)) {
        c->edit_start = b[0] ? at_be64(b + 16) : at_be32(b + 12);
    }
}

static void mp4_walk(struct mp4_ctx *c, long pos, long end, int depth)
{
    int guard = 0;

    if (depth > 8) {
        return;
    }

    while (end - pos >= 8 && guard++ < 256) {
        uint64_t bend, hlen;
        uint8_t fcc[4];
        long p, e;

        if (!mp4_read_hdr(c->fd, pos, end, &bend, &hlen, fcc)) {
            break;
        }

        p = pos + (long)hlen;
        e = (long)bend;
        pos = e;

        if (!memcmp(fcc, "moov", 4)) {
            c->saw_moov = 1;
        }
        if (!memcmp(fcc, "trak", 4)) {
            if (c->audio_entry) {
                continue;
            }
            c->media_ms = c->media_scale = 0;
            c->ticks = c->media_ticks = c->edit_start = 0;
            c->edits = 0;
            mp4_walk(c, p, e, depth + 1);
        } else if ((!memcmp(fcc, "mvhd", 4) || !memcmp(fcc, "mdhd", 4)) && e - p >= 20) {
            uint8_t b[32];
            long rn = e - p > (long)sizeof(b) ? (long)sizeof(b) : e - p;
            uint32_t scale;
            uint64_t dur;

            if (ls_seek(c->fd, p) != p || ls_read(c->fd, b, rn) != rn || b[0] > 1 || (b[0] && rn < 32)) {
                continue;
            }
            scale = at_be32(b + (b[0] ? 20 : 12));
            dur = b[0] ? at_be64(b + 24) : at_be32(b + 16);
            if (!b[0] && dur == UINT32_MAX) {
                dur = 0;
            }
            if (fcc[1] == 'v') {
                c->ms = mp4_duration(dur, scale);
            } else {
                c->media_scale = scale;
                c->media_ticks = dur;
                c->media_ms = mp4_duration(dur, scale);
            }
        } else if (!memcmp(fcc, "stts", 4) && !c->ms && !c->media_ms) {
            mp4_time_table(c, p, e);
        } else if (!memcmp(fcc, "elst", 4)) {
            mp4_edit_list(c, p, e);
        } else if (!memcmp(fcc, "stsd", 4)) {
            mp4_parse_stsd(c, p, e);
        } else if (!memcmp(fcc, "ilst", 4)) {
            mp4_parse_ilst(c, p, e);
        } else if (!memcmp(fcc, "meta", 4) && e - p >= 8) {
            uint8_t probe[8];
            if (ls_seek(c->fd, p) == p && ls_read(c->fd, probe, 8) == 8) {
                /* Standard ISO FullBox has 4-byte version/flags before first child atom. */
                long sub = (!memcmp(probe + 4, "hdlr", 4) || !memcmp(probe + 4, "ilst", 4)) ? p : (p + 4);
                mp4_walk(c, sub, e, depth + 1);
            }
        } else if (!memcmp(fcc, "moov", 4) || !memcmp(fcc, "mdia", 4) || !memcmp(fcc, "minf", 4) ||
                   !memcmp(fcc, "stbl", 4) || !memcmp(fcc, "udta", 4) || !memcmp(fcc, "edts", 4)) {
            mp4_walk(c, p, e, depth + 1);
        }
    }
}

/* Apple's decoder stops at the sample count, so it must never be too low. */
static void set_samples(const struct mp4_ctx *c, struct audio_info *ai)
{
    uint64_t ticks = c->media_ticks ? c->media_ticks : c->ticks;

    ai->v4_ns = (uint64_t)ai->ms * ai->sr / 1000;
    ai->ns = ((uint64_t)ai->ms + 1) * ai->sr / 1000;

    /* The padding counts at the rate of the AAC core. Apple's decoder doubles it for HE-AAC. */
    if (c->samples && !c->is_alac && !c->edits && c->media_scale == c->aac_rate && !(ticks % 1024) &&
        c->samples + c->start_padding + c->end_padding == ticks) {
        ai->ns = c->samples;
        ai->start_padding = c->start_padding;
        ai->end_padding = c->end_padding;
    } else if (c->media_scale == ai->sr && c->edits < 2 && ticks > c->edit_start) {
        ai->ns = ticks - c->edit_start;
    }
}

int read_mp4_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    struct mp4_ctx c;

    memset(&c, 0, sizeof(c));
    c.fd = open_media(path);
    if (c.fd < 0) {
        return -1;
    }

    c.fsz = ls_fsize(c.fd);
    c.t = t;
    if (c.fsz >= 16) {
        mp4_walk(&c, 0, c.fsz, 0);
    }

    finish_tags(c.fd);
    if (!c.ms) {
        c.ms = c.media_ms ? c.media_ms : mp4_duration(c.ticks, c.media_scale ? c.media_scale : c.sr);
    }
    if (!c.audio_entry) {
        const char *why = !c.saw_moov   ? "missing moov"
                          : !c.saw_stsd ? "missing stsd"
                                        : "no supported audio entry";
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "MP4 %s (size=%d entry=%08x)", why,
                  (int)c.fsz, (unsigned)c.entry_type);
        return -1;
    }
    if (c.is_usac) {
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason),
                  "xHE-AAC (USAC) requires conversion to AAC-LC");
        return -1;
    }
    if (!c.ms || !c.supported || c.sr < 8000 || c.sr > 48000) {
        const char *why = c.is_alac && !c.bits                        ? "missing or invalid cookie"
                          : c.is_alac && c.bits != 16 && c.bits != 24 ? "requires 16- or 24-bit"
                          : c.channels > 2                            ? "requires mono or stereo"
                          : !c.supported                              ? "missing or unsupported audio format"
                          : !c.ms                                     ? "missing duration"
                                                                      : "rate outside 8000-48000 Hz";
        LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "%s %s (bits=%u channels=%u rate=%u)",
                  c.is_alac ? "ALAC" : "MP4", why, c.bits, c.channels, (unsigned)c.sr);
        return -1;
    }

    ai->sr = c.sr ? c.sr : 44100u;
    ai->ms = c.ms;
    set_samples(&c, ai);
    ai->kbps = c.avg_bps ? (c.avg_bps / 1000u) : 0u;
    ai->is_audiobook = (uint8_t)(has_ext(path, ".m4b") ? 1 : 0);
    ai->filetype = ai->is_audiobook ? FT_M4B : FT_M4A;
    ai->kind = c.is_alac ? "Apple Lossless audio file" : "AAC audio file";
    ai->vbr = 0;
    ai->mpeg_type = 0;
    ai->is_flac = 0;
    return 0;
}
