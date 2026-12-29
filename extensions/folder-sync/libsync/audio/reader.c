/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

int tag_index(const uint8_t *key, int length)
{
    static const char *const tag_names[NTAGS] = {"TITLE",
                                                 "ARTIST",
                                                 "ALBUM",
                                                 "ALBUMARTIST",
                                                 "GENRE",
                                                 "TRACKNUMBER",
                                                 "TRACKTOTAL",
                                                 "DISCNUMBER",
                                                 "DATE",
                                                 "COMPOSER",
                                                 "REPLAYGAIN_TRACK_GAIN",
                                                 "R128_TRACK_GAIN",
                                                 "ITUNNORM"};

    for (int i = 0; i < NTAGS; ++i) {
        if (key_is(key, length, tag_names[i])) {
            return i;
        }
    }

    return -1;
}

/* The gain fields, for tags that hold other names in fields of their own. */
int gain_index(const uint8_t *key, int length)
{
    int field = tag_index(key, length);

    return field >= T_TRACK_GAIN ? field : -1;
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

static void read_ape_items(struct tags *tags, const uint8_t *p, uint32_t n, uint32_t count)
{
    while (count-- && n >= 8) {
        uint32_t bytes = read_le32(p);
        uint32_t flags = read_le32(p + 4);
        uint32_t key = 0;

        p += 8;
        n -= 8;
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
        p += bytes;
        n -= bytes;
    }
}

/* One packet of the first logical Ogg stream. It can span many pages. */
struct ogg_packet {
    struct reader input;
    uint32_t serial;
    uint32_t pos;  /* Next byte of the packet */
    uint32_t left; /* Its bytes left on this page */
    uint32_t next; /* Next page */
    int ends;      /* The packet ends on this page */
    int failed;    /* The disk did not deliver, unlike a damaged or short file */
};

static const uint8_t *ogg_window(struct ogg_packet *o, uint32_t pos, uint32_t n)
{
    const uint8_t *data;

    if (pos > o->input.size || n > o->input.size - pos) {
        return NULL;
    }
    data = window_at(&o->input, pos, n);
    o->failed |= data == NULL;
    return data;
}

/* Enters the page at next. A new packet starts there, or the open one continues. */
static int ogg_page(struct ogg_packet *o, int first)
{
    const uint8_t *h = ogg_window(o, o->next, 27);
    uint32_t segments, total = 0;

    if (h == NULL || memcmp(h, "OggS", 4) || (h[5] & 1) != !first) {
        return 0;
    }
    segments = h[26];
    if (!o->next) {
        o->serial = read_le32(h + 14);
    } else if (read_le32(h + 14) != o->serial) {
        return 0;
    }

    h = ogg_window(o, o->next + 27, segments);
    if (h == NULL) {
        return 0;
    }
    o->left = 0;
    o->ends = 0;
    for (uint32_t i = 0; i < segments; ++i) {
        total += h[i];
        if (!o->ends) {
            o->left += h[i];
            o->ends = h[i] < 255;
        }
    }
    o->pos = o->next + 27 + segments;
    o->next = o->pos + total;
    return 1;
}

/* Copies the next bytes of the packet, or skips them without a destination. */
static int ogg_read(struct ogg_packet *o, uint8_t *dest, uint32_t n)
{
    while (n) {
        uint32_t part = o->left < n ? o->left : n;

        if (!part) {
            if (o->ends || !ogg_page(o, 0)) {
                return 0;
            }
            continue;
        }
        if (dest != NULL) {
            const uint8_t *data;

            part = part < READ_BLOCK ? part : READ_BLOCK;
            data = ogg_window(o, o->pos, part);
            if (data == NULL) {
                return 0;
            }
            memcpy(dest, data, part);
            dest += part;
        }
        o->pos += part;
        o->left -= part;
        n -= part;
    }
    return 1;
}

static int ogg_word(struct ogg_packet *o, uint32_t *value)
{
    uint8_t word[4];

    if (!ogg_read(o, word, 4)) {
        return 0;
    }
    *value = read_le32(word);
    return 1;
}

/* The active framer checks the complete stream header and supplies duration.
 * Only metadata from the first logical Ogg stream is used. A comment longer than
 * the text pool, such as a picture, is skipped. Returns 0 on a read error. */
static int read_ogg_tags(int fd, struct audio_info *ai, struct tags *tags)
{
    struct ogg_packet o = {.input = {.fd = fd, .size = (uint32_t)ls_fsize(fd)}};
    uint8_t *comment = aligned_buffer(ls_state.tagbuf);
    uint8_t magic[8];
    uint32_t vendor, count, bytes;
    int opus;

    o.input.data = comment;
    comment += WINDOW;
    if (!ogg_page(&o, 1) || !ogg_read(&o, magic, 8)) {
        return !o.failed;
    }
    opus = !memcmp(magic, "OpusHead", 8);
    if (!opus && memcmp(magic, "\1vorbis", 7)) {
        return !o.failed;
    }
    ai->kind = opus ? "Opus audio file" : "Vorbis audio file";
    ai->filetype = opus ? FT_OPUS : 0x4f474720;

    if (!ogg_page(&o, 1) || !ogg_read(&o, magic, opus ? 8 : 7) ||
        memcmp(magic, opus ? "OpusTags" : "\3vorbis", opus ? 8 : 7) || !ogg_word(&o, &vendor) ||
        !ogg_read(&o, NULL, vendor) || !ogg_word(&o, &count)) {
        return !o.failed;
    }

    while (count-- && ogg_word(&o, &bytes)) {
        uint32_t key = 0;

        if (bytes > AT_POOL_CAP) {
            if (!ogg_read(&o, NULL, bytes)) {
                return !o.failed;
            }
            continue;
        }
        if (!ogg_read(&o, comment, bytes)) {
            return !o.failed;
        }
        while (key < bytes && comment[key] != '=') {
            ++key;
        }
        if (key < bytes) {
            at_set_utf8(tags, tag_index(comment, key), comment + key + 1, bytes - key - 1);
        }
    }
    return !o.failed;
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
                read_ape_items(tags, ls_state.tagbuf, size - 32, read_le32(footer + 16));
            }
        }
    } else {
        if (!read_ogg_tags(fd, ai, tags)) {
            ls_close(fd);
            return -1;
        }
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
