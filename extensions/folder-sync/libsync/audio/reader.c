/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

int tag_index(const uint8_t *key, int length)
{
    static const char *const tag_names[NTAGS] = {"TITLE", "ARTIST",      "ALBUM",      "ALBUMARTIST",
                                                 "GENRE", "TRACKNUMBER", "TRACKTOTAL", "DISCNUMBER",
                                                 "DATE",  "COMPOSER"};

    for (int i = 0; i < NTAGS; ++i) {
        if (key_is(key, length, tag_names[i])) {
            return i;
        }
    }

    return -1;
}

int at_is_audio_ext(const char *n)
{
    return has_ext(n, ".opus") || has_ext(n, ".ogg") || has_ext(n, ".oga") || has_ext(n, ".wv") ||
           has_ext(n, ".flac") || has_ext(n, ".m4a") || has_ext(n, ".m4b") || has_ext(n, ".mp4") ||
           has_ext(n, ".mp3") || has_ext(n, ".wav") || has_ext(n, ".aiff") || has_ext(n, ".aif") ||
           has_ext(n, ".aifc") || has_ext(n, ".afc");
}

int probe_audio(const char *path, uint32_t *sr, uint64_t *frames)
{
    int rc = ls_state.options->probe != NULL ? ls_state.options->probe(path, sr, frames) : -1;

    ls_state.no_decoder = rc < 0;
    if (rc > 0) {
        return 1;
    }
    if (!rc) {
        int fd = open_media(path);

        if (fd < 0) {
            return 0;
        }

        ls_close(fd);
    }

    LS_FORMAT(ls_state.skip_reason, sizeof(ls_state.skip_reason), "%s",
              rc < 0 ? "no enabled decoder" : "decoder probe failed");
    return 0;
}

/* The active framer checks the complete stream header and supplies duration.
 * Only metadata from the first logical Ogg stream or the APEv2 footer is used. */
static void read_comments(struct tags *tags, const uint8_t *p, uint32_t n, uint32_t count, int ape)
{
    while (count-- && n >= 4) {
        uint32_t bytes = read_le32(p);
        uint32_t key;

        p += 4;
        n -= 4;
        key = 0;
        if (ape) {
            uint32_t flags;

            if (n < 4) {
                break;
            }
            flags = read_le32(p);
            p += 4;
            n -= 4;
            while (key < n && p[key]) {
                ++key;
            }
            if (key == n || bytes > n - key - 1) {
                break;
            }
            if (!(flags & 6)) {
                at_set_utf8(tags, tag_index(p, key), p + key + 1, bytes);
            }
            bytes += key + 1;
        } else {
            if (bytes > n) {
                break;
            }
            while (key < bytes && p[key] != '=') {
                ++key;
            }
            if (key < bytes) {
                at_set_utf8(tags, tag_index(p, key), p + key + 1, bytes - key - 1);
            }
        }
        p += bytes;
        n -= bytes;
    }
}

static void read_ogg_pages(struct audio_info *ai, struct tags *tags, uint32_t got)
{
    uint32_t offset = 0;

    for (int page = 0; page < 2; ++page) {
        uint32_t segments;
        uint32_t start;
        uint32_t bytes;
        const uint8_t *data;

        if (offset + 27 > got || memcmp(ls_state.tagbuf + offset, "OggS", 4)) {
            break;
        }

        segments = ls_state.tagbuf[offset + 26];
        start = offset + 27 + segments;
        if (start + 8 > got) {
            break;
        }

        bytes = 0;
        for (uint32_t i = 0; i < segments; ++i) {
            bytes += ls_state.tagbuf[offset + 27 + i];
        }
        data = ls_state.tagbuf + start;
        if (!page) {
            int opus = !memcmp(data, "OpusHead", 8);
            if (!opus && memcmp(data, "\1vorbis", 7)) {
                break;
            }
            ai->kind = opus ? "Opus audio file" : "Vorbis audio file";
            ai->filetype = opus ? 0x4f505553 : 0x4f474720;
        } else {
            int opus = ai->filetype == 0x4f505553;
            uint32_t prefix = opus ? 8 : 7;
            uint32_t avail;
            uint32_t vendor;
            uint32_t header;

            if (memcmp(data, opus ? "OpusTags" : "\3vorbis", prefix)) {
                break;
            }
            avail = got - start;
            if (avail > bytes) {
                avail = bytes;
            }
            if (avail < prefix + 8) {
                break;
            }
            vendor = read_le32(data + prefix);
            if (vendor > avail - prefix - 8) {
                break;
            }
            header = prefix + 8 + vendor;
            read_comments(tags, data + header, avail - header, read_le32(data + header - 4), 0);
        }
        offset = start + bytes;
    }
}

static int read_extension_audio(const char *path, struct audio_info *ai, struct tags *tags)
{
    int fd;

    if (!probe_audio(path, &ai->sr, &ai->ns) || !ai->sr || !ai->ns) {
        return -1;
    }

    fd = open_media(path);
    if (fd < 0) {
        return -1;
    }

    ai->vbr = 1;
    ai->mpeg_type = 1;
    if (has_ext(path, ".wv")) {
        long end;
        uint8_t footer[32];

        ai->filetype = 0x57562020;
        ai->kind = "WavPack audio file";
        end = ls_fsize(fd);

        if (end >= 32 && ls_seek(fd, end - 32) == end - 32 && ls_read(fd, footer, 32) == 32 &&
            !memcmp(footer, "APETAGEX", 8)) {
            uint32_t size = read_le32(footer + 12);
            if (size >= 32 && size <= AT_RAW_CAP && size <= (uint32_t)end &&
                ls_seek(fd, end - (long)size) == end - (long)size &&
                ls_read(fd, ls_state.tagbuf, size) == (long)size) {
                read_comments(tags, ls_state.tagbuf, size - 32, read_le32(footer + 16), 1);
            }
        }
    } else {
        long got = ls_read(fd, ls_state.tagbuf, 32768);

        if (got < 0) {
            ls_close(fd);
            return -1;
        }

        read_ogg_pages(ai, tags, (uint32_t)got);
    }

    ls_close(fd);
    return ai->kind != NULL ? 0 : -1;
}

static int read_media(const char *path, struct audio_info *ai, struct tags *t)
{
    if (has_ext(path, ".flac")) {
        if (!probe_audio(path, &ai->sr, &ai->ns)) {
            return -1;
        }
        if (read_flac(path, &ai->sr, &ai->ns, t) < 0) {
            return -1;
        }

        ai->ms = (uint32_t)(ai->ns * 1000ULL / ai->sr);
        ai->filetype = FT_FLAC;
        ai->kind = "FLAC audio file";
        ai->vbr = 1;
        ai->mpeg_type = 1;
        ai->is_flac = 1;
        return 0;
    }
    if (has_ext(path, ".wv") || has_ext(path, ".opus") || has_ext(path, ".oga") || has_ext(path, ".ogg")) {
        return read_extension_audio(path, ai, t);
    }
    if (has_ext(path, ".m4a") || has_ext(path, ".m4b") || has_ext(path, ".mp4")) {
        return read_mp4_audio(path, ai, t);
    }
    if (has_ext(path, ".mp3")) {
        return read_mp3_audio(path, ai, t);
    }
    if (has_ext(path, ".wav")) {
        return read_wav_audio(path, ai, t);
    }
    if (has_ext(path, ".aiff") || has_ext(path, ".aif") || has_ext(path, ".aifc") || has_ext(path, ".afc")) {
        return read_aiff_audio(path, ai, t);
    }

    return -1;
}

int read_audio(const char *path, struct audio_info *ai, struct tags *t, int artwork)
{
    ls_state.picture_needed = artwork;
    ls_state.picture_size = 0;
    memset(ai, 0, sizeof(*ai));
    memset(t, 0, sizeof(*t));
    at_pool_reset();
    if (read_media(path, ai, t) < 0) {
        return -1;
    }
    if (!ai->v4_ns) {
        ai->v4_ns = ai->ns;
    }
    return 0;
}

/* Whether a stored count is this file's, also when marker version 4 wrote it. */
int same_samples(const struct audio_info *ai, uint64_t stored)
{
    return stored == ai->ns || stored == ai->v4_ns;
}

/* The same for a track header. Files without a count compare their duration
 * and sample rate, because the duration only follows from size and bit rate. */
int same_length(const struct audio_info *ai, const uint8_t *header)
{
    uint64_t stored = read_le64(header + 0xbc);

    if (!stored) {
        return !ai->ns && read_le32(header + 40) == ai->ms && read_le32(header + 60) == ai->sr << 16;
    }
    return same_samples(ai, stored);
}
