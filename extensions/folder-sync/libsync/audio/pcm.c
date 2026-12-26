/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static void read_wave_info(int fd, uint32_t csz, struct tags *t)
{
    uint32_t q = 4;

    if (ls_read(fd, ls_state.tagbuf, (long)csz) != (long)csz || memcmp(ls_state.tagbuf, "INFO", 4)) {
        return;
    }

    while (q + 8 <= csz) {
        uint32_t il = read_le32(ls_state.tagbuf + q + 4);
        int tidx;

        if (il > csz - q - 8) {
            break;
        }

        tidx = -1;
        if (!memcmp(ls_state.tagbuf + q, "INAM", 4)) {
            tidx = T_TITLE;
        } else if (!memcmp(ls_state.tagbuf + q, "IART", 4)) {
            tidx = T_ARTIST;
        } else if (!memcmp(ls_state.tagbuf + q, "IPRD", 4)) {
            tidx = T_ALBUM;
        } else if (!memcmp(ls_state.tagbuf + q, "IGNR", 4)) {
            tidx = T_GENRE;
        } else if (!memcmp(ls_state.tagbuf + q, "ICRD", 4)) {
            tidx = T_DATE;
        } else if (!memcmp(ls_state.tagbuf + q, "ITRK", 4)) {
            tidx = T_TRACKNUMBER;
        }
        if (tidx >= 0) {
            at_set_latin1(t, tidx, ls_state.tagbuf + q + 8, il);
        }
        q += 8 + ((il + 1u) & ~1u);
    }
}

static void read_id3_chunk(int fd, uint32_t csz, struct tags *t)
{
    uint32_t tsz;

    if (ls_read(fd, ls_state.tagbuf, (long)csz) != (long)csz || memcmp(ls_state.tagbuf, "ID3", 3) ||
        ls_state.tagbuf[3] < 2 || ls_state.tagbuf[3] > 4) {
        return;
    }

    tsz = at_syncsafe(ls_state.tagbuf + 6);
    if (tsz > csz - 10) {
        tsz = csz - 10;
    }

    at_parse_id3v2_buf(ls_state.tagbuf + 10, tsz, ls_state.tagbuf[3], ls_state.tagbuf[5], t);
}

int read_wav_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h12[12], ch[8];
    int fd = open_media(path);
    long fsz, pos = 12;
    int native_pcm = 0;
    uint32_t sr = 0, blk = 0, bps = 0, byte_rate = 0, data_sz = 0;

    if (fd < 0) {
        return -1;
    }

    fsz = ls_fsize(fd);
    if (fsz < 44 || ls_read(fd, h12, 12) != 12 || memcmp(h12, "RIFF", 4) || memcmp(h12 + 8, "WAVE", 4)) {
        ls_close(fd);
        return -1;
    }

    while (pos + 8 <= fsz) {
        uint32_t csz;
        long cpos;

        if (ls_seek(fd, pos) != pos || ls_read(fd, ch, 8) != 8) {
            break;
        }

        csz = read_le32(ch + 4);
        cpos = pos + 8;
        if (!memcmp(ch, "fmt ", 4) && csz >= 16) {
            uint8_t fmt[16];
            if (ls_read(fd, fmt, 16) == 16) {
                uint32_t channels;

                sr = read_le32(fmt + 4);
                byte_rate = read_le32(fmt + 8);
                blk = read_le16(fmt + 12);
                bps = read_le16(fmt + 14);
                channels = read_le16(fmt + 2);
                native_pcm = read_le16(fmt) == 1 && channels && channels <= 2 && (bps == 8 || bps == 16) &&
                             blk == channels * bps / 8 && sr >= 8000 && sr <= 48000;
            }
        } else if (!memcmp(ch, "data", 4)) {
            data_sz = csz;
        } else if (!memcmp(ch, "LIST", 4) && csz >= 4 && csz <= AT_RAW_CAP) {
            read_wave_info(fd, csz, t);
        } else if ((!memcmp(ch, "id3 ", 4) || !memcmp(ch, "ID3 ", 4)) && csz >= 10 && csz <= AT_RAW_CAP) {
            read_id3_chunk(fd, csz, t);
        }
        if (csz > (uint32_t)(fsz - cpos)) {
            ls_close(fd);
            return -1;
        }

        pos = cpos + (long)((csz + 1u) & ~1u);
    }

    ls_close(fd);
    if (!sr || !data_sz || !blk || data_sz > (uint32_t)fsz) {
        return -1;
    }
    if (!native_pcm && !probe_audio(path, &sr, &ai->ns)) {
        return -1;
    }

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

static uint32_t aiff_ext80_to_u32(const uint8_t b[10])
{
    int exp = (int)(((uint32_t)(b[0] & 0x7fu) << 8) | b[1]) - 16383;
    uint32_t hi = at_be32(b + 2);

    if (exp < 0 || exp > 31) {
        return 0;
    }
    return hi >> (31 - exp);
}

int read_aiff_audio(const char *path, struct audio_info *ai, struct tags *t)
{
    uint8_t h12[12], ch[8];
    int fd = open_media(path);
    long fsz, pos = 12;
    int native_pcm = 0;
    uint32_t sr = 0, frames = 0;

    if (fd < 0) {
        return -1;
    }

    fsz = ls_fsize(fd);
    if (fsz < 38 || ls_read(fd, h12, 12) != 12 || memcmp(h12, "FORM", 4) ||
        (memcmp(h12 + 8, "AIFF", 4) && memcmp(h12 + 8, "AIFC", 4))) {
        ls_close(fd);
        return -1;
    }

    while (pos + 8 <= fsz) {
        uint32_t csz;
        long cpos;

        if (ls_seek(fd, pos) != pos || ls_read(fd, ch, 8) != 8) {
            break;
        }

        csz = at_be32(ch + 4);
        cpos = pos + 8;
        if (!memcmp(ch, "COMM", 4) && csz >= 18) {
            uint8_t comm[18];
            if (ls_read(fd, comm, 18) == 18) {
                frames = at_be32(comm + 2);
                sr = aiff_ext80_to_u32(comm + 8);
                native_pcm = !memcmp(h12 + 8, "AIFF", 4) && at_be16(comm) >= 1 && at_be16(comm) <= 2 &&
                             at_be16(comm + 6) == 16 && sr >= 8000 && sr <= 48000;
            }
        } else if (!memcmp(ch, "NAME", 4) && csz > 0 && csz <= 512) {
            if (ls_read(fd, ls_state.tagbuf, (long)csz) == (long)csz) {
                at_set_latin1(t, T_TITLE, ls_state.tagbuf, csz);
            }
        } else if (!memcmp(ch, "AUTH", 4) && csz > 0 && csz <= 512) {
            if (ls_read(fd, ls_state.tagbuf, (long)csz) == (long)csz) {
                at_set_latin1(t, T_ARTIST, ls_state.tagbuf, csz);
            }
        } else if ((!memcmp(ch, "ID3 ", 4) || !memcmp(ch, "id3 ", 4)) && csz >= 10 && csz <= AT_RAW_CAP) {
            read_id3_chunk(fd, csz, t);
        }
        if (csz > (uint32_t)(fsz - cpos)) {
            ls_close(fd);
            return -1;
        }

        pos = cpos + (long)((csz + 1u) & ~1u);
    }

    ls_close(fd);
    if (!sr || !frames) {
        return -1;
    }
    if (!native_pcm && !probe_audio(path, &sr, &ai->ns)) {
        return -1;
    }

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
