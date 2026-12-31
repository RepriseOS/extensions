/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

const char *at_id3v1_genre(uint32_t g)
{
    /* ID3v1 and Winamp genre codes start at zero. MP4 gnre starts at one. */
    /* clang-format off */
    static const char *const genres[] = {
        "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk",
        "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies",
        "Other", "Pop", "R&B", "Rap", "Reggae", "Rock",
        "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks",
        "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk",
        "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House",
        "Game", "Sound Clip", "Gospel", "Noise", "Alt. Rock", "Bass",
        "Soul", "Punk", "Space", "Meditative", "Instrumental Pop", "Instrumental Rock",
        "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic", "Pop-Folk",
        "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta",
        "Top 40", "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret",
        "New Wave", "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi",
        "Tribal", "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical",
        "Rock & Roll", "Hard Rock", "Folk", "Folk-Rock", "National Folk", "Swing",
        "Fast Fusion", "Bebop", "Latin", "Revival", "Celtic", "Bluegrass",
        "Avantgarde", "Gothic Rock", "Progressive Rock", "Psychedelic Rock", "Symphonic Rock", "Slow Rock",
        "Big Band", "Chorus", "Easy Listening", "Acoustic", "Humour", "Speech",
        "Chanson", "Opera", "Chamber Music", "Sonata", "Symphony", "Booty Bass",
        "Primus", "Porn Groove", "Satire", "Slow Jam", "Club", "Tango",
        "Samba", "Folklore", "Ballad", "Power Ballad", "Rhythmic Soul", "Freestyle",
        "Duet", "Punk Rock", "Drum Solo", "A Cappella", "Euro-House", "Dance Hall",
        "Goa", "Drum & Bass", "Club-House", "Hardcore", "Terror", "Indie",
        "BritPop", "Afro-Punk", "Polsk Punk", "Beat", "Christian Gangsta Rap", "Heavy Metal",
        "Black Metal", "Crossover", "Contemporary Christian", "Christian Rock", "Merengue", "Salsa",
        "Thrash Metal", "Anime", "JPop", "Synthpop",
    };
    /* clang-format on */
    return g < sizeof(genres) / sizeof(genres[0]) ? genres[g] : NULL;
}

static int id3_text_field(const uint8_t *frame, uint8_t ver)
{
    static const struct {
        char short_id[4];
        char long_id[5];
        int field;
    } fields[] = {
        {"TT2", "TIT2", T_TITLE},       {"TP1", "TPE1", T_ARTIST},      {"TAL", "TALB", T_ALBUM},
        {"TP2", "TPE2", T_ALBUMARTIST}, {"TCO", "TCON", T_GENRE},       {"TCM", "TCOM", T_COMPOSER},
        {"TYE", "TYER", T_DATE},        {"TRK", "TRCK", T_TRACKNUMBER}, {"TPA", "TPOS", T_DISCNUMBER},
    };

    if (ver != 2 && !memcmp(frame, "TDRC", 4)) {
        return T_DATE;
    }

    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        const char *id = ver == 2 ? fields[i].short_id : fields[i].long_id;

        if (!memcmp(frame, id, ver == 2 ? 3 : 4)) {
            return fields[i].field;
        }
    }
    return -1;
}

/* Read the frame length with a fallback for non-syncsafe v2.4 sizes. */
static uint32_t id3_frame_size(const uint8_t *frame, uint8_t ver, uint32_t left)
{
    if (ver == 2) {
        return ((uint32_t)frame[3] << 16) | at_be16(frame + 4);
    }
    if (ver == 4 && at_syncsafe(frame + 4) <= left) {
        return at_syncsafe(frame + 4);
    }

    return at_be32(frame + 4);
}

/* Prefer the label following a parenthesized code, otherwise use the ID3v1 name. */
static void expand_genre(struct tags *t)
{
    const uint8_t *text = t->v[T_GENRE];
    int len = t->n[T_GENRE];
    uint32_t code = 0;
    int pos = 1;
    const char *name;

    if (text == NULL || len < 3 || text[0] != '(') {
        return;
    }

    while (pos < len && text[pos] >= '0' && text[pos] <= '9') {
        code = code * 10u + (uint32_t)(text[pos++] - '0');
    }
    if (pos == 1 || pos == len || text[pos] != ')') {
        return;
    }

    ++pos;
    if (pos < len) {
        t->v[T_GENRE] = text + pos;
        t->n[T_GENRE] = len - pos;
        return;
    }

    name = at_id3v1_genre(code);
    if (name != NULL) {
        t->v[T_GENRE] = (const uint8_t *)name;
        t->n[T_GENRE] = (int)strlen(name);
    }
}

static void set_text(struct tags *t, int field, uint8_t encoding, const uint8_t *data, uint32_t size)
{
    if (encoding == 0) {
        at_set_latin1(t, field, data, size);
    } else if (encoding == 1) {
        at_set_utf16(t, field, data, size, -1);
    } else if (encoding == 2) {
        at_set_utf16(t, field, data, size, 1);
    } else if (encoding == 3) {
        at_set_utf8(t, field, data, size);
    }
}

static void read_text_frame(struct tags *t, int field, const uint8_t *data, uint32_t size)
{
    if (field < 0 || t->v[field] != NULL || size < 2) {
        return;
    }

    set_text(t, field, data[0], data + 1, size - 1);
    if (field == T_GENRE) {
        expand_genre(t);
    }
}

/* TXXX and COMM hold a name before their text. COMM has a language before the name. */
static int has_name(const uint8_t *frame, uint8_t ver)
{
    return ver == 2 ? !memcmp(frame, "TXX", 3) || !memcmp(frame, "COM", 3)
                    : !memcmp(frame, "TXXX", 4) || !memcmp(frame, "COMM", 4);
}

static void read_named_frame(struct tags *t, int comment, const uint8_t *data, uint32_t size)
{
    uint8_t name[24];
    uint32_t pos = comment ? 4 : 1, length = 0;
    uint32_t unit, low;
    uint8_t encoding;

    if (size <= pos) {
        return;
    }

    encoding = data[0];
    unit = encoding == 1 || encoding == 2 ? 2 : 1;
    low = encoding == 2 ? 1 : 0;
    if (encoding == 1 && size - pos >= 2 && (data[pos] == 0xfe || data[pos] == 0xff)) {
        low = data[pos] == 0xfe;
        pos += 2;
    }

    for (;; pos += unit) {
        if (size - pos < unit) {
            return;
        }
        if (!data[pos] && (unit == 1 || !data[pos + 1])) {
            break;
        }
        if (length == sizeof(name) || (unit == 2 && data[pos + 1 - low])) {
            return;
        }
        name[length++] = data[pos + (unit == 2 ? low : 0)];
    }
    pos += unit;
    set_text(t, gain_index(name, (int)length), encoding, data + pos, size - pos);
}

void at_parse_id3v2_buf(const uint8_t *buf, uint32_t len, uint8_t ver, uint8_t flags, struct tags *t)
{
    uint32_t pos = 0;
    int hdr_sz;

    if (ver == 3 && (flags & 0x40u) && len >= 4) {
        uint32_t ext = at_be32(buf);

        if (ext > len - 4) {
            return;
        }
        pos += 4 + ext;
    } else if (ver == 4 && (flags & 0x40u) && len >= 4) {
        uint32_t ext = at_syncsafe(buf);

        if (ext >= 6 && ext <= len) {
            pos += ext;
        }
    }

    hdr_sz = (ver == 2) ? 6 : 10;

    while (pos + (uint32_t)hdr_sz <= len) {
        const uint8_t *fh = buf + pos;
        uint32_t fsz;
        uint32_t skip;

        if (fh[0] == 0) {
            break;
        }

        pos += (uint32_t)hdr_sz;
        fsz = id3_frame_size(fh, ver, len - pos);
        if (fsz == 0 || fsz > len - pos) {
            break;
        }

        /* ID3v2.4 may prefix the text with a data length indicator. */
        skip = ver == 4 && (fh[9] & 1u) && fsz >= 4 ? 4 : 0;
        if (has_name(fh, ver)) {
            read_named_frame(t, fh[0] == 'C', buf + pos + skip, fsz - skip);
        } else {
            read_text_frame(t, id3_text_field(fh, ver), buf + pos + skip, fsz - skip);
        }
        pos += fsz;
    }
}

static void find_picture(const uint8_t *data, uint32_t prefix, uint32_t offset, uint32_t size)
{
    for (uint32_t k = 0; k + 3 <= prefix; ++k) {
        if (memcmp(data + k, "\xff\xd8\xff", 3) && memcmp(data + k, "\x89PN", 3)) {
            continue;
        }

        ls_state.picture_offset = offset + k;
        ls_state.picture_size = size - k;
        break;
    }
}

/* The ID3 frame length can exceed the tag scratch by several MiB. Keep
 * the text pool at the end of tagbuf intact while walking the frame headers. */
void read_mp3_tags(int fd, uint32_t length, uint8_t ver, uint8_t flags, struct tags *tags)
{
    struct reader input = {.fd = fd, .size = 10 + length, .data = aligned_buffer(ls_state.tagbuf)};
    uint32_t pos = 10, header = ver == 2 ? 6 : 10;

    if (ver >= 3 && (flags & 0x40)) {
        const uint8_t *ext = window_at(&input, pos, 4);
        uint32_t bytes;

        if (ext == NULL) {
            return;
        }
        bytes = ver == 3 ? at_be32(ext) : at_syncsafe(ext);
        if (bytes > length) {
            return;
        }
        pos += bytes;
        if (ver == 3) {
            pos += 4;
        }
    }

    for (unsigned i = 0; i < 4096 && pos + header <= input.size; ++i) {
        const uint8_t *frame = window_at(&input, pos, header);
        uint32_t left;
        uint32_t size;

        if (frame == NULL || !frame[0]) {
            break;
        }

        left = input.size - pos - header;

        size = id3_frame_size(frame, ver, left);
        if (!size || size > left) {
            break;
        }

        if ((frame[0] == 'T' || has_name(frame, ver)) && size <= WINDOW - header) {
            frame = window_at(&input, pos, header + size);
            if (frame == NULL) {
                return;
            }
            at_parse_id3v2_buf(frame, header + size, ver, 0, tags);
        } else if (!ls_state.picture_size &&
                   ((ver >= 3 && !memcmp(frame, "APIC", 4)) || (ver == 2 && !memcmp(frame, "PIC", 3)))) {
            uint32_t prefix = size < WINDOW ? size : WINDOW;
            const uint8_t *data = window_at(&input, pos + header, prefix);
            if (data == NULL) {
                return;
            }
            find_picture(data, prefix, pos + header, size);
        }
        pos += header + size;
    }
}
